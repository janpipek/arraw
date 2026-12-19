# A base look is a gain and a curve under the tone controls

Status: accepted, 2026-12-10 (proposed 2026-12-08). The open points of the study are settled in
the sections marked "Decided" and "Deferred" below. The evidence is the
[curve check review](../reviews/claude-sonnet-5-5_2026-12-08_curve-check.md).

A RAW developed with default settings is a plain linear render: no baseline exposure and no base
curve (`RawImport.cpp` turns off every LibRaw brightening, `ToneSettings` and `ToneCurveSettings`
default to identity). ADR 010 and ADR 013 chose that on purpose: every control has a true neutral,
and nothing is the default rendering of every photograph. Across eight scenes the result has a
median L\* of 20.7 against 25.2 for the camera JPG, and p99 of 61 against 85. It is darker and
flatter than the camera, LightCraft, RapidRAW and greycard. `--exposure 1.3` repairs the top end
but lifts the shadows. Adding Contrast and Blacks still leaves p1 at 6.6 against 2.9: a gain is
not enough, because the camera has a real S (darker shadows, a lifted upper mid). The chroma gap
mostly follows the tone: C\* goes from 9.6 to 12.0 with the tone alone (camera 11.4).

These decisions are made by the user (2026-12-08):

- **Looks, option B.** A look is a base tone rendering applied *underneath* the controls: a
  baseline exposure and a base tone curve, possibly with a small colour term. Every slider stays at
  0 and means "relative to the look". Several looks are offered. **Linear** is exactly today's
  rendering. **Standard** is the default for new photographs.
- **No per-camera looks** for now. There is one global set.
- **Existing edits are Linear.** A sidecar that names no look renders exactly as before.
- **No formal versioning.** A shipped look is immutable. A change that alters pixels is a *new*
  look with a new stable id (`standard-2`), and the display name is separate from the id. Old
  sidecars keep their id, and new photographs get the newest default. A sidecar that names a look
  this build does not know (from a newer build) falls back with a warning. It does not fail.
- **Standard is fitted** to the camera JPG (the embedded preview), with as few parameters as
  possible. The other editors are not a target (amended 2026-12-10; it was "between the median of
  the other renderers and the camera JPG"). The fit is a later task. This ADR says only how a look
  is defined and fitted.

The question this ADR answers is **where the look sits in the chain**. The recommendation, the
alternatives and the experiments that would settle what is still open follow.

## What exists today (read 2026-12-08)

- `developToCurveInput` (`PointwisePlan.h`): `toWorking` (camera matrix and white balance, one
  3x3), the local Temp/Tint gain, `× exposureGain`, `shapeTone`, Presence. Then
  `developPixel` runs the tone curves, `rollHighlights` (knee `1 − 0.5·amount/100`, so 0.875 at the
  default amount of 25) and `adjustColor` (ADR 027). The output transform (`EncodedForOutput.cpp`)
  is the only clamp.
- `shapeTone` crosses to `x = Y^(1/2.2)` once, applies Contrast about `greyPivot` (0.4587), then the
  windows, and scales RGB by the luminance ratio. It is skipped entirely when `shapesTone` is false,
  as it is for every default render today.
- Masks (ADR 044) re-resolve `exposureGain`, the contrast slope and scale, and the shifts per
  pixel, from `clamp(global + Σ)` (`amountsAt`; the shader mirrors this near line 370 and uses its
  own `greyPivot` constant).
- The four user curves are 1024-entry tables, which the GPU reads as one 1024x1 RGBA32F texture
  (ADR 033).
- `defaultStateFor(encoding)` already gives a RAW a non-neutral start (colour NR 25, ADR 039),
  while the descriptor default stays neutral. A sidecar that records a state applies it onto the
  neutral default (ADR 019, note 2026-10-05).
- `ThumbnailCache::developedKey` hashes `settingsToJson(state.settings)`. Checkpoints compare plan
  prefixes (ADR 011, ADR 045).
- **"Look" is taken.** `arraw::Look`, `lookOf`, `withLook`, `AppliedLook`, `SettingScope::Look`,
  Python's `with_look`, and UI strings about snapshots ("the current look") all mean *a bundle of
  settings to carry onto a photograph*. ADR 056 calls snapshots "per-photo looks".

## Decision (proposed)

### 1. Name: *Base Look*; today's `Look` becomes `CopiedSettings`

Decided: the concept is a **Base Look** in the panel and the docs. In code, the C++ type is
`BaseLookId`, the key `baseLook`, the CLI flag `--base-look`, and Python's `base_look`.

To free the word, today's `arraw::Look` (a bundle of settings to carry onto another photograph) is
renamed to `CopiedSettings`, with the names built on it (`lookOf`, `withLook`, `AppliedLook`,
`SettingScope::Look`, Python's `with_look`) following. This is a breaking change to the public API
and to Python (about 190 occurrences in `include/`, `src/` and `tests/`), made as a separate,
purely mechanical change **before** the Base Look is implemented, and it is not part of this
decision's implementation. UI strings and docs that say "look" for a snapshot or a copy ("park a
look", "the current look") are reworded in the same change.

### 2. The chain

```
source ─ toWorking·2^b ─ [local Temp/Tint] ─ ×2^exposure ─┐
  ┌─ x = Y^(1/2.2) ─ L(x) ─ Contrast about P ─ Shadows/Highlights ─ Blacks/Whites ─ back to Y ─┘
  └─ Presence ─ [curve input tap] ─ user curves ─ shoulder ─ colour block (ADR 027) ─ output
```

`b` is the look's baseline exposure, `L` is its curve, and `P = L(greyPivot)` is the look's image of
the value that Linear pivots Contrast on (amended 2026-12-10; the draft had
`P = L(greyPivot · 2^(b/2.2))`, see E5).

**(a) The baseline is a gain composed into `toWorking`.** Below the crossing every step is
linear, so a scalar commutes with the white balance, the matrix, the local Temp/Tint gain and
Exposure. *Before or after white balance* therefore gives the same pixels, to rounding. What
decides is which code must change:

| Option | Verdict |
|---|---|
| In the decode (LibRaw `bright`, or a scale in `RawImport`) | Rejected. The 16-bit integer output has no headroom (`highlight = 0`), so it clips. It changes what noise reduction and the lens stage see. A look change would re-decode. |
| The default value of the Exposure setting (darktable's scene-referred +0.7 EV) | Rejected by decision 1: the slider would not start centred. |
| Added to `exposureGain`, or a scalar beside it | Gives the same pixels. `amountsAt` and the shader must add `b` *after* the local clamp, or a mask would lose range. Acceptable. |
| **Composed into `toWorking`** | **Chosen.** No per-pixel cost, and no change to `amountsAt`, the shader or the uniform layout. Local exposure and Temp/Tint stay relative by commutation. Noise reduction reads the as-shot row and never `toWorking` (`Denoise.h`). |

Every stage after the baseline sees it exactly as it would see the Exposure slider. So every
property already shown for Exposure carries over: Presence measures the source before white balance
and exposure, the white-balance picker reads the boundary before the chain, and the ADR 044 mask
tests hold.

**(b) The curve comes first in the perceptual block, before Contrast.** `shapeLuminance` becomes
`toPerceptual → L → Contrast → windows → toLinear`, and the colour follows by the ratio (ADR 013).

| Option | Sliders mean | Curve-editor histogram | Extra per pixel | Verdict |
|---|---|---|---|---|
| **b1: before Basic Tone, inside its crossing** | They act on the look's output. Shadows lifts what *looks* like shadow, and Blacks and Whites move the look's own ends. | Includes the look | One table read. Default renders now pay the crossing. | **Chosen** |
| b2: after Basic Tone and Presence, before the tap | They act before the look. The S then stretches or squeezes each window, so Blacks is weaker under a strong toe and the same numbers mean different things under each look. | Includes the look | A second crossing (two `pow`s) | Rejected |
| b3: after the user curves, before the shoulder | As b2. The curve's x-axis also stops matching the picture (ADR 010, "histograms live in the curve's space"). | Excludes the look | None if composed into the luma table | Rejected |
| b4: as base *values* of Contrast and Blacks, `resolveTone(look + user)` | Base plus user clamps, so a slider has a dead end. Masks lose range through the same clamp (ADR 044). | n/a | None | Rejected. It cannot make the toe (see the review). Still useful as a zero-code calibration probe. |
| b5: after the shoulder (a display LUT) | The colour block judges chroma before the look, and a curve there could clip, which belongs to the output alone (ADR 033). | Excludes the look | One table read | Rejected |

Under b1, **Contrast pivots on `P = L(greyPivot)`** and not on the constant `greyPivot`. Otherwise
Contrast would shift the mid-tones under every look but Linear. The draft's pivot, where the look
puts a metered grey, is rejected: under Standard it lands at L\* 76, near p95 of the fitted scenes, so
Contrast +50 darkened the median by 5.4 L\* and acted as a brightness control. `P` is a plan field (`TonePlan` gains
`contrastPivot`), and the shader's local path reads it in place of its constant. Linear resolves
`P` to the constant itself, not through `L`, so its bits do not change.

**(c) The look feeds the shoulder, and does not replace it.** If the look replaced the shoulder,
Linear would lose the default roll that today's renders have (decision 3 would break), Filmic
Highlights would lose its meaning, and there would be two display transforms (ADR 010). So:

- `L` is a curve on `[0, 1]` that continues at slope one above 1, as the user curves do (ADR 033).
  Headroom stays distinct for Highlights, Whites and the shoulder.
- `L(0) = 0`. The slope at 1 is positive, so white is never pinned. That is ADR 013's objection to
  an S that flattens into white.
- In v1 the look has no shoulder term. Filmic Highlights stays an absolute amount, default 25.

With `b ≈ 1.3`, clipped sensor white arrives at about 1.5 in the perceptual coordinate, so the
top 1.3 stops are shaped by the shoulder alone. If that is too abrupt against the camera, there are
two ways out:

- c2: `L`'s table covers `[0, xMax]`, so the look can roll gently before the shoulder;
- c3: the look sets the Filmic Highlights *default* for new photographs, as `defaultStateFor` sets
  colour NR, and the slider shows that value.

Experiment E1 decides between them.

**(d) No colour term in v1.** Tone is applied by luminance ratio, so chromaticity is kept and
Oklab and CIELAB chroma scale roughly with lightness. Brightening alone took C\* from 9.6 to 12.7,
which overshoots the camera's 11.4. A colour term is added only if E2 finds a residual after the
tones are matched. If one is added, it is:

- an Oklab chroma factor `k` at the head of `adjustColor`, after the shoulder (ADR 027), composed
  multiplicatively with Saturation (`k·(1 + s)`), so the slider keeps its full range and stays
  relative;
- unused under Black & White;
- one that keeps neutrals neutral, so the white-balance picker is unaffected.

Its cost would be an Oklab round trip (cube roots) on every default render, which E4 must price.
Placing it before the shoulder was considered: the shoulder's fade would then desaturate the
look's boost in highlights, which is camera-like but is exactly what ADR 027 moved the colour
controls away from.

**(e) What each tool now means.**

- **Exposure** stays linear stops, relative to `b`.
- **The curve input tap** and the curve-editor histogram include the look. `curveInputFieldsOf`
  must tie the look's table, or `sameAtTap` would accept a stale sample.
- **The output histogram, the clipping overlay** (ADR 055) and **the white-balance picker** do not
  change mechanically.
- **Masks:** the look is global, and local Basic Tone deltas act on its output exactly as the
  global sliders do. So "every pixel's tone scale is one the global sliders could produce" (ADR 044)
  still holds. A per-mask look is a non-goal.
- **ADR 013's amplitudes stay as they are.** Retuning them would change old edits.

### 3. Plan, checkpoints, GPU, cost

- **Plan.** The plan holds resolved numbers, not the id (ADR 011): a scaled `toWorking`, a
  `CurvePlan baseCurve` in `PointwisePlan` (not in `TonePlan`, which is copied per pixel as
  `PixelAmounts`), and `contrastPivot`. Linear resolves to a scale of exactly 1, an inactive curve
  and the constant pivot, so its renders are bit-identical and `test_RenderDigest` does not move.
  The field-count pins in `test_ProcessingPlan.cpp` move: `PointwisePlan` from 7 to 8, and
  `TonePlan` from 8 to 9.
- **Checkpoints.** The setting's stage is `Stage::Pointwise`. Changing the look resumes from the
  rung before Pointwise and never redoes noise reduction, lens correction or spots.
- **Caches.** Because shipped looks are immutable, the id alone is a sound key for every
  persistent cache (thumbnails, snapshot thumbnails). With mutable looks those caches would go
  stale silently across builds. `developedKey` gains `"baseLook"` through `settingsToJson`, so
  every cached developed thumbnail is regenerated once.
- **GPU.** No change for the baseline. The curve becomes row 1 of the curves texture (1024x2), with
  a `baseCurve` flag, a `contrastPivot` uniform and a new probe stop `AfterBaseLook` for parity.
  `shapesTone` is true whenever the curve is active. The texture is uploaded on every pointwise run
  of a Standard photograph (32 KB).
- **Cost.** Default renders go from no crossing to one crossing, one table read and the Contrast
  `pow` at slope 1. That is negligible on the GPU and to be measured on the CPU (E4). If it
  matters, skip the Contrast `pow` when the slope is exactly 1.

### 4. Definition, immutability and the fit

- **Catalogue.** Looks live in a private catalogue (`src/core/BaseLooks.cpp`). Each entry has:
  - `id`, a token of `[a-z0-9-]`, at most 32 characters;
  - a display `name`;
  - `offered`, which is false once the look is superseded;
  - `baselineEv`;
  - a `ToneCurve` of at most 16 points, resolved by the same `curvePlanFor` as the user curves
    (Fritsch–Carlson monotone spline, 1024 entries). So the shader needs no new interpolation.
- **v1 ships two looks:** `linear` ("Linear": 0 EV, identity curve) and `standard` ("Standard").
  Entries are never removed. A superseded look stays resolvable and is shown only on photographs
  that use it.
- **Immutability is a test, not a promise.** A test pins sampled values of every shipped look's
  resolved table and its baseline, to 1e-6. A change to `curvePlanFor` that moves a shipped look
  fails it as well. That protects user curves too.
- **The fit** is an offline `uv` script in the repository. The corpus manifest is committed; the
  RAW files are not. The fit works like this:
  1. Render Linear in the working space through the Python bindings.
  2. Apply candidate `(b, points)` plus the default shoulder in NumPy.
  3. Minimise the squared L\* error at quantiles p1 to p99 against the camera JPG, on non-adaptive
     shots (no ALO, DRO or HDR), with the fewest parameters that fit. The other editors are not used.
  4. Verify by rendering the winning candidate through `arraw-cli` once it is in the catalogue.

### 5. Storage, defaults and unknown ids

- **The setting.** It is a leaf of `DevelopSettings`, `baseLook`, of a new leaf kind `BaseLookId`:
  - its codec spells it as a string;
  - its group is Tone;
  - its section is the new `CopySection::BaseLook`, appended so that no value moves;
  - it is **`Applicability::RawOnly`**: a camera JPEG is already rendered, and a look on it would
    render it twice;
  - its stage is `Stage::Pointwise`.

  It belongs in the develop state, not beside it like the negative: a look change costs no
  re-decode, which is ADR 049's whole reason for separating the negative.
- **Defaults.** The descriptor default is `linear`, the neutral that every document assumes.
  `defaultStateFor(raw)` gives the newest default, `standard`. Therefore:
  - a v1–v3 sidecar that records a state reads as Linear;
  - a photograph with no sidecar, or with marks only (`activeStatePresent` false, ADR 056), starts
    from Standard;
  - **Reset** moves an old photograph to the newest default;
  - `DevelopState{}` built by hand through the library or Python is Linear, as colour NR is 0 there
    today.
- **Sidecar.** The sidecar holds `arraw:baseLook="standard"`. Per ADR 051 this is a key an older
  reader must not ignore, because it would render Linear, so the sidecar version is **raised once,
  to 4**, with frozen v4 fixtures. A new look id later is a value, not a format change, so it
  raises nothing.
- **An unknown id** comes from a newer build and is not an error:
  - it reads with a warning (`Notice::BaseLookUnknown`, on the photograph);
  - it resolves to the newest known look of the same family (the id before `-N`), else to the
    newest default;
  - the token is kept and written back unchanged until the photographer picks a look. This is the
    rule ADR 049 uses for an unknown demosaic token.

  At the command line an unknown id is a usage error, because the person is present (ADR 008).

### 6. Copy, paste and presets: carried by default (the brief suggested otherwise)

The brief proposed that the look not be pasted by default, since it "belongs to the photo like
white balance". It does not follow: White Balance *is* in `defaultCopySections`. More to the point,
every tone slider is relative to the look. Pasting the sliders without the look onto a Linear
photograph reproduces the numbers and not the picture, which defeats the paste. There are no
per-camera looks, so the usual reason to hold something back (a different body) does not apply.
The recommendation is **`CopySection::BaseLook` in `defaultCopySections`**:

- it is skipped between a RAW and a non-RAW by `sectionApplies`, as White Balance is;
- a partial develop preset carries it only when saved with it;
- snapshots and history carry it, because it is in the state.

The alternative is copyable but not in the defaults. It stays one checkbox away, at the cost above.

### 7. Command line, Python, public API

- **Public API.** `include/BaseLooks.h` provides:
  - `struct BaseLookInfo { std::string_view id, name; bool offered; }`;
  - `std::span<const BaseLookInfo> baseLooks()`;
  - `linearBaseLook`;
  - `defaultBaseLook()`.

  The definitions stay private, so ADR 018 binds ids and names only.

  *Amended 2026-12-11:* the one exception is `baseLookCurve(id)`, the curve alone, which the curve
  editor draws as its overlay. The widget library (`arraw-app-ui`) does not include `src/core`, so a
  private header is no way for it to read the curve. The function is for display: a
  look fitted some other way (Match Camera) must still be able to give a sampled `ToneCurve` of its
  shape, and the baseline exposure and the definition stay private.
- **Command line.** `export --base-look ID` comes from the descriptor. `--help` lists the offered
  ids, so no new command name is reserved (ADR 006). `info` prints the id and name, and marks a
  superseded look.
- **Python.** `settings.base_look`, `Photo.with_(base_look=…)` and `arraw.base_looks()`.

### 8. Tests

The tests follow ADR 004: end to end through the committed synthetic DNG fixtures and generated
ramps. No camera file is committed.

- **Linear is today.** Render digests are unchanged, and the frozen v1–v3 sidecars render
  bit-identically.
- **Defaults.** A RAW without a sidecar gets `standard` and a PNG gets `linear`. Reset returns to
  the newest default.
- **Exposure is unchanged by the look.** At the `AfterExposure` probe, Standard at `e` equals Linear
  at `e + b`.
- **The pivot holds.** Contrast ±100 leaves `P = L(greyPivot)` fixed.
- **Monotonicity.** ADR 013's corners pass under every shipped look.
- **Masks.** ADR 044's "mask k on g equals global g + k" passes under Standard.
- **The picker.** The white-balance picker returns the same Kelvin under both looks.
- **Unknown ids.** An unknown id falls back with the notice, and the token survives a sidecar round
  trip.
- **Paste.** Copy and paste carries the section, and skips it between a RAW and a JPEG.
- **Parity.** CPU and GPU agree per look, at the `AfterBaseLook` stop.
- **Immutability.** The pin test of §4, and a catalogue check: ids unique and well formed,
  `L(0) = 0`, monotone, a positive slope at 1.

## Deferred: Match Camera (decided 2026-12-10)

A look fitted *per photograph* from the embedded preview (LightCraft's approach, study Q2) is
recorded as a possible later extension. It is not part of v1, and nothing in v1 may make it harder.
It is per photo and not per camera, so it does not conflict with "no per-camera looks". The
constraints on this ADR's implementation:

- **The plan holds numbers, not the id** (section 3). A fitted look is then just another source of
  a scale, a `CurvePlan` and a pivot.
- **A look's definition is separate from its catalogue lookup.** `baselineEv` and a `ToneCurve` of at
  most 16 points are a value type that the resolver takes. The catalogue is one way to obtain one,
  not the only way. A fitted look would be the same value stored with the photo.
- **The sidecar token stays extensible.** `baseLook` is an id, and an id the build does not know
  falls back with a notice (section 5). A later `match-camera` id may be accompanied by its stored
  knots, so that a photo always renders the same and does not drift when the fit changes.
- **No assumption that the catalogue is closed.** The panel, `baseLooks()`, the CLI and Python must
  treat the list of looks as data, and the copy section carries whatever the state holds.
- **The embedded preview stays reachable** from the develop pipeline's input side. Nothing in v1
  removes it.

Open for later: where the fit runs and how long it takes, how a RAW without a usable preview behaves,
and how ALO and DRO in the preview are presented (a feature for some, an inconsistency across a shoot
for others).

## Deferred: DNG `BaselineExposure` (decided 2026-12-10)

DNG files cannot be read at present, so there is nothing to honour yet. Noted for later, not
developed now. When DNG import exists, the leaning (study Q3) is to add the file's
`BaselineExposure` to the look's baseline for that file, as darktable and RapidRAW do. The baseline
is a gain composed into `toWorking` (section 2a), so the addition is one more scalar there. v1
needs nothing for it.

## Decided: no EXIF exposure compensation (2026-12-10)

The baseline does not cancel the photographer's exposure compensation. The compensation was a
deliberate choice, and the camera JPG keeps it as well (study 5.4). A look is the same gain for every
photograph, and it is not metered per shot. A "normalise to metered exposure" action may come later,
as an explicit step and not as a default.

## Decided: no makernote compensation (2026-12-10)

ALO, DRO and Active D-Lighting are ignored. They are tone adjustments, not gains, and no baseline
term is derived from them.

## Decided: fit priority (2026-12-10)

Standard is fitted for the Sony A6400 and A6700, the photographer's current cameras, and is
validated on them first. Other bodies (the 400D, the 80D, the G16) get whatever match falls out of
the same curve, and a poor match there is acceptable for now. They must not pull the fit away from
the Sony bodies: weight the fit towards them, and report the per-body error separately.

## Decided: Filmic Highlights stays at 25 (2026-12-10)

The shoulder default stays at 25, for Linear and for Standard, so Linear stays bit-identical. A check
on blown regions ([review](../reviews/claude-opus-5-5_2026-12-10_filmic-highlights.md)) found that a
shoulder of 0 is worse under Standard: the baseline pushes about 1.6 stops past white, which then clip
flat and colourless. The shoulder and the look's curve do not fight in the fit, and refitting the
curve with the shoulder off did not help. A shoulder of 50 is closer to the camera (rms 1.66 / 1.63
against 1.70 / 1.81 L\* on the A6400 / A6700). It is left to a later look (`standard-2`), as ADR
option c3, together with the roll-off above L\* 75 that all candidate curves miss.

The photographer said that Linear with a shoulder of 0 would also be acceptable, since there are few
historical images to lose. That latitude is available if a later change needs it, but nothing needs it
now.

## Decided: blown areas stay white, so the shoulder anchors to the clip (2026-12-10)

The shoulder never reaches 1.0, so a sensor-clipped pixel renders light grey whenever the chain does
not lift it far above 1: 248 of 255 at a clipped value of 1.0, 253 at 2. A render that lowers
Exposure, pulls a curve down or applies a mask shows grey where the photograph is blown. That is not
wanted. Decided (option 1 of the discussion): the roll **anchors to the clip level** `c`, the
luminance a sensor-saturated pixel has where it reaches the shoulder, and a pixel at `c` renders as
exactly 1.0 **whatever Exposure is**, so that lowering Exposure darkens everything except blown areas
(greycard's behaviour, study Q6; Lightroom's grey is not wanted).

- `c` is computed by the plan from the sensor white through `toWorking`, the exposure gain, the
  baseline and the Basic Tone steps and curves. Under masks it is per pixel (one scalar).
- The knee scales with `c` (it is a fraction of it), so Exposure below 0 does not collapse the roll.
  The roll between the knee and `c` has slope 1 at the knee and slope 0 at `c`, and ends on exactly 1.0.
- `c` is kept above the knee by a margin, so the roll never degenerates to a hard clip.
- The luminance is anchored, and the existing chroma fade neutralises a clipped white's cast.
- This changes ADR 010's shoulder and its mirror in the shader, so it is its own change with its own
  ADR once prototyped. Linear's bits change too (accepted: few historical images). The colour block
  stays after the shoulder (ADR 027).
- **Mechanism, amended 2026-12-11** ([review](../reviews/claude-opus-5-5_2026-12-11_shoulder-anchor.md)).
  The prototype of a per-photograph `c` gave white at every Exposure, but it leaves a blown sky grey
  under Dehaze and under masks, and its bridge below the clip was too steep at Exposure below 0. The
  mechanism now to be prototyped is option B: a clip signal from the *source* pixel (a smoothstep of
  the minimum channel near saturation, over a band of 0.5 to 1 EV), blended to white after the roll.
  It follows masks, Presence, curves and white balance by itself. The goal above is unchanged; a wider
  bridge band (0.5 to 1 EV) is accepted.

- **Prototype result, 2026-12-11** ([review](../reviews/claude-opus-5-5_2026-12-11_clip-signal.md)):
  option B holds clipped areas at exactly 255 at every Exposure, and under Dehaze, masks and white
  balance. Chosen: a band of **1.0 EV**, active **only for RAW (camera-native) sources**, where a value
  of 1 means sensor saturation. The band is lifted at every Exposure, so lowering Exposure no longer
  recovers the last stop below clipping; only Filmic Highlights 0 turns that off. The mechanism is
  [ADR 061](061-blown-areas-stay-white-a-clip-signal-from-the-source-blends-to-white-after-the-shoulder.md).
- **Accepted limitation: vignetting correction.** The lens stage (ADR 050) runs before the chain and
  multiplies the source by a gain that is not clipped, so in a corner with a gain above 1 a pixel that
  is not clipped can read as saturated. With a lowered Exposure, bright smooth corners then turn white.
  The remedy is a lower vignetting amount (0 to 150 %).
- **Postponed, not rejected: a per-pixel sensor white.** The lens stage would pass each pixel's own
  gain `g` on, as option (a) of the review: it writes `g` into alpha for RAW sources (today a
  synthesised 1), and the chain reads `s = smoothstep(lo·g, g, min(source))` and writes alpha 1. The
  alternative is a separate one-channel plane, bound as a second texture (option b). It would remove
  the limitation above. It is **not done**, for its complexity: alpha gets a second meaning for RAW,
  it touches ADR 050, and spots, the preview and the GPU texture must carry it. Revisit if the corner
  whitening is reported in practice. It would also be the home of a per-pixel "unrecoverable" weight
  when highlight reconstruction exists.

## Decided: colour target, curve overlay, non-RAW (2026-12-10 to 12-11)

- **Colour (E2): Sony Neutral is the target, and v1 has no colour term** (section 2d stands). Standard
  matches Sony Neutral in colour; a photographer who wants more uses Vibrance or Saturation. A
  more saturated look, or a hue-dependent term, would be a later look (`standard-2` or a new id) once the
  same scenes exist in both Creative Styles and with reds, skin, cyan and magenta.
- **The curve editor shows the base curve** as a faint, non-editable overlay. The histogram includes
  the look (section 2e).
- **Non-RAW and linear DNG (Q12): postponed.** DNG cannot be read yet. The look stays RAW-only
  (section 5), and the question returns with DNG import.

## Experiments that settle what is open

- **E1, shoulder.** Fit with the shoulder fixed at 25 and with it free. If p90–p99 miss by more
  than 2 L\* with it fixed, choose c2 or c3.
  *Result (2026-12-08, `arraw-cli`, 8 sample RAWs, +1.3 EV, contrast 40, blacks -30 standing in for the
  curve):* shoulder 0 / 25 / 50 moves the mean p90-p99.5 deviation from the in-camera JPG by under
  0.5 L\* (mean within about +/-1.2 L\* at all three), so the fixed shoulder of 25 is adequate and
  neither c2 nor c3 is needed. The per-image spread (rms about 5 L\*, worst 9) comes from scene
  exposure, not the shoulder: the Canon 80D files sit 4-9 L\* below the camera, the Sony and 400D
  files about 3 L\* above, which is evidence for E3.
- **E2, colour.** Measure the chroma ratio per hue sector after the tones are matched. Within ±10%:
  no colour term.
- **E3, per camera.** Fit `b` per body (Sony A6400, 80D, 400D). A spread above about 0.5 EV makes
  a per-camera *baseline* the first extension. This is what DNG's `BaselineExposure` exists for.
  *Caveat (2026-12-08):* fit only on shots whose in-camera JPEG is not adaptive (Canon Auto Lighting
  Optimizer off, Sony DRO off, a standard or neutral style). In the sample set the four 80D shots have
  ALO on, and their p90-p95 deviation from one global fit spreads 8-12 L\* against about 2 L\* for the
  Sony and 400D shots, so that spread looks like ALO, not the body. The 400D JPEG is also far
  contrastier than every editor in the mid-tones, so for tone shape the camera JPEG alone is a weak
  target there. *Decided 2026-12-10:* a poor match on the 400D is acceptable, and the other renderers
  are not used as a fallback target (see the fit priority below).
  *Result (2026-12-08, joint fit on 17 RAWs, 5 bodies, embedded previews as target):* per-body baselines
  are stable within a body (best gains span about 0.1 EV on the A6400 and G16) and the A6400 and A6700
  agree within 0.1 EV, but the Canon G16 sits about 0.9 EV below the Sony bodies; with no per-body gain
  the G16 shots are 16-19 L\* off. The threshold of 0.5 EV is crossed, so a per-model baseline is the
  first extension (see the review's joint-fit section). Four bodies are still thin (one non-adaptive
  shot each for the A6700 and the 400D, none for the 80D).
- **E4, cost.** Time the CPU Pointwise pass at 24 MP, Linear against Standard, with and without a
  colour term.
  *Provisional result (2026-12-16, whole 24 MP CPU export, loaded machine):* Standard costs about
  +0.85 s wall and +33 % CPU over Linear. The Pointwise pass alone, and the skip of the slope-1 `pow`,
  are not yet measured and stay open.
- **E5, pivot.** Under Standard, compare Contrast ±50 about `P` and about `greyPivot`, and check
  the change in median L\*.
  *Result (2026-12-10, [fit review](../reviews/claude-opus-5-5_2026-12-10_base-look-fit.md), 7 Sony
  shots, low-key scenes):* the median moves by about ±5.3 L\* about the draft's `P`, ±2.8 about the
  constant `greyPivot`, and ±1.2 about `L(greyPivot)`, which is what Contrast does under Linear.
  `P = L(greyPivot)` is adopted. Linear resolves to the constant, so its bits do not change.

## Consequences

- Photographs without edits change appearance once, in the app, the thumbnails and `arraw-cli
  export`. Edited photographs do not change.
- **ADRs to annotate on acceptance:**
  - 010 and 013: the default rendering now has a toe and an S, and Linear keeps the neutral their
    argument needs;
  - 011 and 033: the new order, and a tap that includes the look;
  - 019 and 051: the key, and v4;
  - 044: the look is global;
  - 049: its token rule is reused.
- **Non-goals:** per-camera looks; DCP or ICC camera profiles (ADR 003); 3D LUT or creative film
  looks ([parked-ideas.md](../ideas/parked-ideas.md)); a look *amount* slider; per-mask looks;
  ADR 013's single-sigmoid question; mapping Lightroom's profiles.
