# Blown areas stay white: a clip signal from the source blends to white after the shoulder

Status: proposed, 2026-12-11. The evidence is the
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

- Linear's bits change only where the source's min channel is within 1 EV of saturation. At Exposure 0 that
  band is lifted by about 10 levels (max 16). Under Standard it is at most 2. ADR 060 accepts this.
- **Exposure, Highlights and masks no longer darken the top stop of the sensor's range in proportion.** At
  Exposure -1 under Linear that band is lifted by a mean of 49 levels. Its detail survives, stretched, and at
  1:1 it shows a little more grain (tile sd about 0.5 to 2-3 levels at Linear -2). Filmic Highlights 0 is the
  way to see that stop unaltered.
- Pixels with one or two channels clipped and the third within the band are whitened, which removes coloured
  fringes. A future highlight reconstruction supplies its own "unrecoverable" weight in place of
  `smoothstep(m)`, and never computes `s` from reconstructed values.
- ADR 010's "approaches white without reaching it" holds for the shoulder alone, and its note is annotated.
- Tests: exactly white for a clipped RAW source at Exposure -2, 0 and +2, under Dehaze 60, under a mask with
  Exposure -1, and at 3000 K; bit-identical below the band; chroma spread never grows; a JPEG source is
  unchanged; Filmic Highlights 0 is unchanged; GPU parity. The seven shoulder tests that feed mid-grey values
  become properties of the band. Two end-to-end tests (`test_Cli.cpp`, `test_Develop.cpp`) use a neutral DNG
  fixture whose bright patches sit in the band, and are rewritten the same way.

## Alternatives

- **A clip level anchored in the chain.** Right for global settings, but per pixel it needs a second tone
  evaluation under masks and Presence, and it bridges over 0.19 EV.
- **A per-photograph clip level, masks as a documented limit.** Dehaze on a blown sky is too common to accept.
- **A band of 0.5 EV:** grainier, and it misses 255 on the Canon 80D. **A band of 1.5 EV:** outside what ADR
  060 accepted, and it hazes edges.
- **A spatially smoothed signal:** no grain, but halos at every edge of a blown area.
