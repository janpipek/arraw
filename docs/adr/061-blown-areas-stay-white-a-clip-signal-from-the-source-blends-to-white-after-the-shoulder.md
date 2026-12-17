# Blown areas stay white: a clip signal from the source blends to white after the shoulder

Status: accepted, 2026-12-17 (proposed 2026-12-11), on the user's "go on" after the implementation review
(recorded by the implementer; Jan Pipek to confirm this is his decision). Implemented (CPU, GPU and tests) without the per-pixel sensor white. The evidence is the
[shoulder-anchor review](../reviews/claude-opus-5-5_2026-12-11_shoulder-anchor.md) (a first prototype that
failed) and the [clip-signal review](../reviews/claude-opus-5-5_2026-12-11_clip-signal.md) (the chosen one).
It follows from a decision in [ADR 060](060-a-base-look-is-a-gain-and-a-curve-under-the-tone-controls.md).

## Context

ADR 010's shoulder approaches white without reaching it, so a sensor-clipped pixel renders light grey: 248
at Exposure 0, 188 at -1, 137 at -2. It gets greyer whenever Exposure, Basic Tone, a curve, Dehaze or a mask
pulls it down, and it keeps any white-balance cast (128,210,255 at 3000 K). ADR 060 decided (2026-12-10)
that blown areas stay white whatever Exposure is.

A first prototype anchored the roll to a per-photograph clip level `c`. It missed masks and Presence (a blown
sky stayed 153 under Dehaze), it bridged to white over 0.19 EV, which speckled the sky, and it raised chroma
by up to 229 levels. It was dropped.

## Decision

- **The clip signal.** For each pixel, `s = smoothstep(lo, hi, m)`, where `m` is the minimum of the three
  channels of the pixel as it enters the pointwise chain. `lo = 2^-1` and `hi` is just below 1 (for example
  0.99) to absorb white levels that land a little short. The band is **1 EV** wide. `m = 1` means every
  white-balanced channel reached LibRaw's clip (`highlight = 0`).
- **The blend.** After the shoulder and before the colour block: `colour <- colour + s * (1 - colour)`. A pixel
  with `s = 0` is not touched, so everything more than 1 EV below saturation is bit-identical to ADR 010. The
  shoulder keeps its shape and the Filmic Highlights amount keeps its meaning.
- **Where it applies.** Only to camera-native (RAW) sources, and only when Filmic Highlights is above 0.
  Filmic Highlights 0 stays the true neutral (ADR 010), and blown areas then follow Exposure. JPEG, TIFF and
  working-space sources are unchanged, because a value of 1 does not mean sensor saturation in them.
- **What follows from where it is.** The signal comes from the source, so masks, Presence, curves, Basic Tone
  and white balance cannot grey a blown area or tint it. The blend moves toward neutral white, so it never
  adds chroma. The colour block (ADR 027), the Vignette effect and grain act later and may move white when
  asked to. So does Colour Grading's highlight tint.
- **The band is fixed at 1 EV,** not driven by the Filmic Highlights amount. That could come later.
- **Implementation.** A plan field (`clipBandLow`, with `1/(hi - lo)` precomputed) set by `planFor` for
  camera-native sources when the knee is finite, and a named function beside `rollHighlights`
  (`whitenClipped`). CPU (`TonePlan.h`, `PointwisePlan.h`) and GPU (`develop.frag`, one float in the pointwise
  block's padding, in the same place as the CPU) change together. The `AfterShoulder` probe includes the
  blend. The field is part of `PointwisePlan`'s `==`, so the render digest and checkpoint keys follow.

### Known limitation: vignetting correction

The lens stage (ADR 050) runs before the chain and multiplies the source by a gain that is not clipped.
In a corner with a gain above 1, a pixel that is not clipped can read as saturated. With a lowered Exposure,
bright smooth corners then turn white (about 1.1 M pixels on an A6400 frame at Exposure -1). **Accepted for
now.** The remedy is a lower vignetting amount (0 to 150 %).

### Postponed, not rejected: a per-pixel sensor white

The lens stage would pass each pixel's own gain `g` on, as the review's option (a): it writes `g` into alpha
for RAW sources (today a synthesised 1), the chain reads `s = smoothstep(lo * g, hi * g, min(source))`, and
alpha is 1 on output. The alternative is a separate one-channel plane bound as a second texture. It would
remove the limitation above. It is **not done**: alpha gets a second meaning for RAW, it touches ADR 050,
and spots, the preview and the GPU texture must carry it. Revisit if corner whitening is reported in
practice. It would also be the home of a per-pixel "unrecoverable" weight when highlight reconstruction
exists.

## Consequences

*Measured on the implementation (2026-12-17).* On the A6400 `XYW02519` and the A6700 `_A671547`, a
clipped pixel (every channel at LibRaw's clip) exports as exactly 255 at Exposure 0, -1 and -2 under
Standard. Against the commit before, at Exposure 0 a Standard render moves in luminance by at most 1.35
levels (A6400) and 2.15 (A6700), which agrees with the "at most 2" below. The largest move of a single
channel is 4 and 5 levels (6 with colour noise reduction off); it equals the largest rise of the
minimum channel, because the blend makes near-white colours more neutral, which is its purpose. The
chroma spread of a changed pixel never grows in the working space (tested); in 8-bit sRGB output it
grows by at most one level, from rounding.

- Linear's bits change only where the source's min channel is within 1 EV of saturation. At Exposure 0 that
  band is lifted in luminance by a mean of about 7 to 8 levels (max 17 on the A6400, 20 on the A6700; the
  largest single channel moves 25 and 32). Under Standard the luminance moves by at most 2. ADR 060 accepts this.
- **Exposure, Highlights and masks no longer darken the top stop of the sensor's range in proportion.** At
  Exposure -1 under Linear that band is lifted by a mean of 49 levels. Its detail survives, stretched, and at
  1:1 it shows a little more grain (tile sd about 0.5 to 2-3 levels at Linear -2). Filmic Highlights 0 is the
  way to see that stop unaltered.
- Pixels with one or two channels clipped and the third within the band are whitened, which removes coloured
  fringes. A future highlight reconstruction supplies its own "unrecoverable" weight in place of
  `smoothstep(m)`, and never computes `s` from reconstructed values.
- **Colour noise reduction runs before the chain and can leave a few clipped pixels short of white.** It is
  on by default for a RAW and moves colour from the surroundings into clipped pixels, so the chain's
  input, which the signal reads, can have a minimum channel below 0.99 there. Measured on the A6700 at
  Exposure -2: 78.2% of the decode's clipped pixels are exactly 65535 in 16 bits (91.3% of the interior
  two pixels from the boundary), and in 8 bits 99.97% are 255, the lowest 253; with colour noise
  reduction at 0, 100%. So "exactly white" holds for the chain's input, not the decode. Accepted; carrying
  the signal from the decode is the same plumbing as the postponed per-pixel sensor white and would fix
  this and the vignetting limitation together.
- **Cached thumbnails stay as they were.** The film-strip key (`ThumbnailCache::developedKey`) and the
  snapshot key (`snapshotThumbnailKey`) hash the file and the settings, not the engine's rendering, so
  existing photographs keep grey-sky thumbnails until their settings change. This predates the change
  (the Base Look has it too); an engine render version in both keys is a separate step (see `docs/todo.md`).
- Filmic Highlights 0 turns the blend off with the shoulder; it is the way to see the sensor's top stop
  unaltered.
- ADR 010's "approaches white without reaching it" holds for the shoulder alone, and its note is annotated.
- Tests: exactly white for a clipped RAW source at Exposure -2, 0 and +2, under Dehaze 60, under a mask with
  Exposure -1, and at 3000 K; bit-identical below the band; chroma spread never grows; a JPEG source is
  unchanged; Filmic Highlights 0 is unchanged; GPU parity. The source gate leaves the pure shoulder tests
  (`test_Tone.cpp`, `test_ToneCurve.cpp`) alone. Two end-to-end tests (`test_Cli.cpp`, `test_Develop.cpp`) use a neutral DNG
  fixture whose bright patches sit in the band, and are rewritten the same way.

## Alternatives

- **A clip level anchored in the chain.** Right for global settings, but per pixel it needs a second tone
  evaluation under masks and Presence, and it bridges over 0.19 EV.
- **A per-photograph clip level, masks as a documented limit.** Dehaze on a blown sky is too common to accept.
- **A band of 0.5 EV:** grainier, and it misses 255 on the Canon 80D. **A band of 1.5 EV:** outside what ADR
  060 accepted, and it hazes edges.
- **A spatially smoothed signal:** no grain, but halos at every edge of a blown area.
