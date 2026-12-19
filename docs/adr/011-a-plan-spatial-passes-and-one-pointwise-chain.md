# Development is a plan, a few spatial passes, and one pointwise chain

`develop` is currently a single fused pass: resolve one matrix, multiply every
pixel, done. Tone, colour, spots, lens corrections and noise reduction are all
still to come, and the obvious next move — one `applyX` buffer-to-buffer
function per setting, called in order — would be the wrong one. Ten pointwise
adjustments as ten passes is ten traversals of a gigabyte and nine intermediate
buffers, and on the GPU nine extra render targets, to compute something that is
one arithmetic expression per pixel.

## Decision

**Stages are of two kinds, and the difference decides everything else.**

*Pointwise* stages depend only on the pixel and, sometimes, its coordinate:
white balance, the camera matrix, exposure, tone, HSL, the Oklab colour
controls, grading, black and white, vignette, grain. They fuse into one pass,
and the first three fuse further into a single 3x3 and a scalar.

*Spatial* stages need neighbours or a different geometry: demosaic, chromatic
aberration, distortion, spots, noise reduction, sharpening, crop and resample.
Each is genuinely a pass, `ImageBuffer` to `ImageBuffer`, and each names its
input and output reference frames per ADR 009.

**A `ProcessingPlan` is computed once per photograph and both backends consume
it.** It holds everything the settings imply — the composed matrix, the
exposure gain, later the tone curve and colour coefficients. This is ADR 009's
rule, stated there for geometry, applied to the whole pipeline: no backend
derives anything from `DevelopSettings` itself. The plan is also, in time, the
GPU's uniform block.

**The order lives in one function.** `developPixel(plan, context, colour)` is
the fixed sequence as a pure function of one pixel, so the order is readable in
one place and testable without a buffer. The loop over the buffer is then too
small to hide anything, and the fragment shader's `main` is a hand-written
mirror of the same sequence, held to it by per-stage comparison tests rather
than by generation — as ADR 009 chose, and as `main`'s `image.frag` is already
built.

**The plan carries what is the same for every pixel; the context carries what
is not.** Pointwise does not mean colour-only: a vignette darkens the edge and
not the centre, and grain is a pattern in space, both of which ADR 009 gives
composition-frame coordinates. So the context holds the pixel's position in
each frame the chain reads — the buffer, the image and the composition — and
everything per-photograph stays in the plan: the aspect a mask shape needs, a
grain seed, mask geometry. `main`'s fragment shader arrived at the same split,
taking `vUV`, `vImageUV` and `vFrameUV` as varyings while reading `aspect` from
its uniform block. A stage can then be held to the rule rather than to taste,
and the chain stays pure and fusible.

**The change from scene-linear to perceptual encoding is a stage in that
sequence**, not something each operation does for itself. ADR 010 puts exposure
and white balance in scene-linear and tone and colour in a perceptual
coordinate; naming the crossing keeps every stage's input unambiguous, and
keeps the two encodings from being converted back and forth per control.

**Intermediate values are read back by asking for them, not with callbacks.**
A caller names where to stop and receives what is there. It is one mechanism
that behaves the same on both backends — the GPU branches on a uniform, which
is what `main` does for its curve-input histogram. An event and handler
interface would fire naturally on the CPU and have to be faked on the GPU,
where the intermediate values never exist as a buffer; that is the divergence
ADR 009 exists to prevent. Writing several taps in one pass, through multiple
render targets, is the optimisation to reach for when a measured frame cost
asks for it.

**Looking and continuing are two verbs.** `sample(tap)` hands back pixels to
measure; `stopAfter(boundary)` hands back a `RenderCheckpoint` to carry on
from. They are different questions with different answers, and one call
returning both — pixels, plus a checkpoint that may or may not be there — would
have a return type whose meaning depended on an argument.

A *tap* is a named position inside the pointwise chain, declared beside
`developPixel` so that the name and the position cannot drift, and each one
documents the encoding it hands back. The first is the curve input: after white
balance, the matrix, exposure and the crossing into the perceptual coordinate,
immediately before the tone curve, which is where ADR 010 puts a curve widget's
x-axis. `main` has exactly this, as `curveInput` — "stop after Basic Tone +
gamma-encode". Its second tap needs no equivalent here: `wbInput` stops
*before* white balance, and the start of the pointwise chain is the end of the
pass before it, so a white-balance picker reads a boundary rather than a tap.

**A pass boundary is a place where a buffer exists anyway.** Every spatial
stage is a pass, and the fused pointwise chain is one too, so the pixels at a
pass's end exist whether or not anyone asks for them; keeping one costs a
reference rather than a traversal. Inside a fused pass there is no buffer at
all — a colour is in registers between exposure and tone — which is why a tap
is not a checkpoint. Which boundaries exist is a property of the resolved plan
rather than of the stage list: a stage whose setting is off is not a pass, and
its boundary collapses onto the one before it.

**Out-of-band information does get a sink.** Warnings, progress and
cancellation are about the operation rather than the image, carry no pixels,
and behave identically on both backends, so they travel on a caller-supplied
channel. Its first customer already exists: a RAW that declares no white
balance is decoded with a substituted illuminant, and `RawImport.cpp` has been
carrying a comment asking for somewhere to say so.

**A render can resume, and what it resumes from carries its own provenance.**
`stopAfter` produces a `RenderCheckpoint` — pixels, the boundary they were
taken at, and the part of the plan that made them — and a request can
`resumeFrom` one. ADR 015 says where those pixels may live: on the host as an
`ImageBuffer`, or on a graphics device, which is the same idea with the same
validity rule. Not a boundary number: handing over a bare buffer and a stage
is how a stale render happens, silently and in colour. Only pass boundaries are
checkpoints, for the reason above. ADR 012 says what a plan is resolved from,
and therefore what a checkpoint's provenance amounts to.

Provenance stays on the checkpoint rather than on the buffer. `ImageBuffer` is
a plain raster by ADR 001, and one that knew which pipeline made it would be
the partially populated state that ADR forbids.

**A checkpoint is validated by comparing plans, not by hashing them.** A stored
copy of the plan and `==` is exact, needs no hash function, and cannot drift
from what actually executes; next to a buffer of hundreds of megabytes, a few
hundred bytes of plan is free. Float equality is sound here because these are
values our own code derived deterministically from the same inputs, not
measurements — and the failure direction is safe, since a NaN never compares
equal and simply recomputes. Large payloads, such as a Brush raster or a long
Spot list, are compared by revision rather than by value.

This only works if the plan genuinely holds everything the stages consume. That
is the same discipline ADR 009 states for transforms, and comparing plans is
what makes a violation fail rather than merely be untidy.

**Every input a stage consumes sits in that stage's block** — whether it came
from the settings, from the photograph's metadata, or from the render request.
A decode resolution belongs to the decode block, a noise-reduction quality to
the noise block, a target size to the resample block at the end. Then a
preview's early downsample cannot satisfy a full-quality export, while changing
only the output size reuses the whole prefix before it — both by construction,
with no case to write. Policies resolve away: a block holds the concrete
numbers its stage executes, never a "draft" for something later to interpret,
for the same reason ADR 009 has the plan hold transforms rather than the
settings that imply them.

**The plan is partitioned by stage, and prefixes are compared up to a point.**
Comparing whole plans would defeat the purpose: nudging Exposure would discard
a noise-reduction result that does not depend on it. So the plan holds one
block per stage, `stagesOf` lists them in pipeline order, and the comparison is
a fold that stops at the checkpoint's stage:

```cpp
constexpr auto stagesOf(const ProcessingPlan& p) {
    return std::tie(p.decode, p.lens, p.spots, p.noise, p.pointwise);
}

bool prefixMatches(const ProcessingPlan& a, const ProcessingPlan& b, Stage after) {
    const auto left = stagesOf(a), right = stagesOf(b);
    const auto last = static_cast<std::size_t>(after);
    return [&]<std::size_t... I>(std::index_sequence<I...>) {
        return ((I > last || std::get<I>(left) == std::get<I>(right)) && ...);
    }(std::make_index_sequence<stageCount>{});
}
```

There is no per-stage line to forget, and the list itself is guarded twice: a
`static_assert` that the tuple's size equals the number of stages, and, under
`__cpp_reflection` on the one compiler that has it, that the plan's field count
does too. That is the arrangement ADR 008 already uses for the descriptor
table.

> **Note (2026-09-22).** ADR 015 builds this fold, and the shape above is ahead
> of the code in two ways. The plan is still flat — none of `decode`, `lens`,
> `spots` or `noise` is a block yet — so `stagesOf` groups *fields* by the pass
> that consumes them and grows into the partition above as each block arrives.
> And `Stage` names the boundaries that exist, which today are `Pointwise` and
> `Geometry`. The fold, the tuple-size `static_assert` and the argument for
> exact float comparison are all as written here. The `__cpp_reflection` guard
> is not in place: no compiler we build with supports it, so a field added to
> the plan and forgotten here still compiles, and a test asserting that a
> full-depth `prefixMatches` agrees with `operator==` stands in for it.

That partition also makes structural a property currently held by a comment:
ADR 007 has the demosaic use the as-shot multipliers so that the temperature
slider does not invalidate the most expensive cache in the program. With the
as-shot gains in the decode block and the balanced matrix in the pointwise
one, changing a temperature *cannot* reach the decode prefix.

**Two verbs, deliberately.** *Develop* is the photographic act a photographer
performs on a photograph; *render* is producing pixels from it. So
`DevelopSettings` and `develop()` on one side, `RenderRequest` and
`RenderCheckpoint` on the other, and the reimplementation plan's "render
request" keeps its meaning.

## Consequences

- **Each tap costs a render.** Two histograms from different points in the
  chain means three renders, until multiple outputs are implemented.
- **The pointwise chain cannot be inspected between stages for free**, which is
  the price of not paying for nine intermediate buffers. `sample` buys back
  exactly the points that are asked for.
- **A sampled buffer declares its own encoding, and one of them has no name
  yet.** `ColorEncoding` carries the meaning of an `ImageBuffer`'s samples, but
  `NamedEncoding` lists only linear Rec.2020, sRGB, Display P3 and Adobe RGB.
  The curve input is perceptual (ADR 010), so the stage that crosses into that
  coordinate brings a name with it, and the tap is self-describing rather than
  a buffer whose numbers mean something only its caller knows.
- **`developPixel` must stay branch-light.** It runs per pixel, so settings
  that are off should fall out in the plan rather than as a test inside the
  loop.
- **`sample`, `stopAfter` and the diagnostics sink are decided here and
  implemented with their first callers** — the histogram, the resuming
  processor and the import warning respectively. None is added as an unused
  field, and `developPixel` likewise gains its context when a stage first reads
  one.
- **`resumeFrom`, `RenderCheckpoint` and the stage-partitioned plan are decided
  here and built with the processor that caches them** — ADR 007's promotion
  path, where callers stop resuming by hand and simply call `render` again.
  ADR 015 brought part of that forward: `RenderCheckpoint` and the prefix fold
  are built, because deciding where GPU pixels live needed them to be real,
  while `stopAfter` and `resumeFrom` still wait for the processor.
  ([ADR 024](024-renders-stop-and-resume-at-pass-boundaries.md) builds them:
  `developUntil` and `resumeFrom` on the CPU, a resuming `developOnGpu`, and
  the GUI preview as their first caller.)
- **A stage's kind is part of its definition.** Anything pointwise that later
  needs a neighbour, such as clarity or a local contrast, becomes a spatial
  stage and a pass of its own rather than being smuggled into the chain.

## Note, 2026-10-03

The tone curve ([ADR 033](033-the-tone-curve-is-four-monotone-curves-in-the-perceptual-coordinate.md))
is built and sits between `shapeTone` and `rollHighlights`, so the curve input
tap is that position: after Basic Tone, immediately before the curves. The tap
definition above holds as written. The curves are part of the plan's pointwise
group and of the Pointwise pass's inputs (a second texture on the GPU), so
nothing about checkpoints changes. The tap itself is still unbuilt.

## Note, 2026-10-04

The curve input tap is built
([ADR 035](035-the-curve-input-is-sampled-through-the-render-and-binned-on-the-host.md)).
`Tap::CurveInput` and `sample(source, state, tap, request)` are public and sit
beside `develop` and `developUntil`; `sample` returns pixels and never a
checkpoint, as decided above. The position is `developToCurveInput` in
`ProcessingPlan.h`, the prefix `developPixel` itself calls. On the GPU the tap
is the existing `AfterTone` probe. The tapped colours go through geometry and
the resize in linear light, as a render does, and are then encoded into the
named `NamedEncoding::Rec2020Gamma22`. So the Consequence about a sampled
buffer declaring its own encoding is met.

## Note, 2026-10-06

Texture, Clarity and Dehaze ([ADR 041](041-texture-clarity-and-dehaze-read-a-context-of-log-luminance.md)) need neighbours but act on tone
inside the chain. The Consequence above, that such a stage "becomes a spatial
stage and a pass of its own", is amended for them: the neighbourhood is a
*context*, a reduced-resolution side image of the pointwise pass's input made
by its own spatial steps (a few GPU renders a base), and the chain reads it at
the pixel's coordinate. It is not a pass boundary and has no checkpoint; it is
recomputed whenever the pointwise pass runs. `developPixel(plan, colour,
context)` gains the context this ADR promised, as a `PixelContext` after the
colour. It has no default: a zero context is not "none" but every base at
log2 = 0, so a two-argument overload serves callers without Presence and
asserts that the plan has it off. The curve input tap is after
Presence, which Lightroom counts as Basic, so "after Basic Tone, immediately
before the curves" still holds.

## Note, 2026-10-06 (progress)

Progress and cancellation are built
([ADR 042](042-a-decode-or-a-render-reports-progress-and-stops-on-request.md)).
They are not part of the diagnostics sink: they travel on a second
caller-supplied type, `ProgressChannel`, passed as a nullable pointer beside
`DiagnosticLog&`. The "channel" above is therefore two types. They differ in
direction, in their thread rules and in their lifetime, and ADR 042 sets out
why they are kept apart rather than merged.

## Note, 2026-10-08

Mask geometry joins the plan's pointwise group as [ADR 044](044-local-adjustments-are-masked-deltas-summed-into-the-chain.md) specifies; a brush's strokes are compared by pointer and then contents rather than by a revision.

## Note, 2026-10-08 (pointwise block)

`ProcessingPlan` now has one member per stage: `denoise`, `pointwise`,
`geometry`, `resize`, `effects`. `stagesOf` is a flat `std::tie` of those five,
the shape this ADR sketched, and `prefixMatches` compares whole blocks. The
drift guard that this ADR and ADR 015 wanted from reflection is `fieldCount`
(`tests/support/FieldCount.h`): a test pins `fieldCount<ProcessingPlan> ==
stageCount`, so a member added outside a stage block fails it. The pointwise
fields are `PointwisePlan` (`src/core/PointwisePlan.h`), whose tone part is
`TonePlan` (`src/core/TonePlan.h`); `curveInputFieldsOf` ties
`toWorking`, `tone` and `presence`, and tests pin `fieldCount<PointwisePlan> ==
6` and `fieldCount<TonePlan> == 8`. See
`docs/ideas/pipeline-restructuring-plan.md`.

## Note, 2026-10-09 (the ladder)

`stopAfter` and `resumeFrom` stay, but the processor that cached the
checkpoints is now the engine's: `CheckpointLadder` with `resumeOrDevelop` and
`resumeOrDevelopOnGpu` hold, search and refresh the rungs by the rule above,
and every render runs one stage table through one driver. See
[ADR 045](045-a-render-runs-one-stage-table-and-keeps-its-checkpoints-on-a-ladder.md).

## Note, 2026-12-11 (the base look)

[ADR 060](060-a-base-look-is-a-gain-and-a-curve-under-the-tone-controls.md) adds to the pointwise chain: the baseline is a gain in `toWorking`, so the order of the
stages is unchanged, and the base curve is the first step of the perceptual block (`toPerceptual`,
the curve, Contrast, the windows, `toLinear`). The curve-input tap, and so the histogram, includes
the look. A look change resumes before `Stage::Pointwise`, sharing every earlier checkpoint.
