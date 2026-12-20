# Review: linear DNG and external tools, implementation (claude-opus-5-5, 2026-12-20)

## L1 — Linear camera-space rendering, with blown pixels neutralised (round 1)

Scope: `git diff HEAD` plus `tests/test_LinearRender.cpp`, against `docs/ideas/linear-dng-plan.md`
(L1, "The linear plan", Review resolution 1 and 13), ADR 064 section 2 and the L1 entry of
plan-steps-2.json. Overall the step does what the plan asks: `Rendering` and
`RenderRequest::rendering`, `ProcessingPlan::rendering` compared before the stages (so linear and
developed checkpoints never match), the pointwise block reduced to `gain × diag(delta)`, effects
emptied, `ClipTarget::LargestChannel` on both backends with the GPU field in the old padding word,
tagging in `develop` and `Renderer`, and refusals in `developUntil`, `resumeFrom` and
`resumeOrDevelop`. The developed path is unchanged: default `ClipTarget::White`, and `blendClipped`
returns `whitenClipped` exactly. No threading or lifetime problems found. Findings, most severe first:

1. **Medium: the device entry points take a linear request that the CPU refuses, and tag it
   wrongly.** `developOnGpu` (both overloads, any `stopAfter`), the resume overload and
   `resumeOrDevelopOnGpu` (`src/gpu/GpuDevelop.h`) have no `refuseLinear`. Because
   `plannedRequest` now keeps `rendering`, they build linear checkpoints and device ladders, and
   their results and checkpoints are tagged in the working encoding while holding camera values.
   `canResumeFrom` can also answer `true` for a linear request (it only plans) where `resumeFrom`
   would refuse. Only `Renderer::develop` retags. Today nothing in the app sends a linear request
   down those paths, so nothing breaks yet, but the two backends no longer agree, and a later front
   end (B7/L3 previews) could get a wrongly tagged buffer. Options: (a) refuse `LinearCamera` in the
   GPU checkpoint and ladder entry points as the CPU does (keeping `developOnGpu(..., Effects)` for
   `GpuRenderDevice`), with a test; (b) retag in `GpuRenderDevice::develop` / the readback, not in
   `Renderer`, so the `RenderDevice` contract stays true on its own. (a) is the smaller change and
   matches ADR 064 ("refuse until a front end needs one").

2. **Medium (design, from ADR 061): the linear blend neutralises unclipped pixels that the lens
   pass lifts into the clip band.** `clipSignal` reads the pixel as it enters the chain, after
   denoise, lens and spots. A vignetting correction of 1.6 at the corners lifts an unclipped pixel
   such as `(0.4, 0.6, 0.5)` to `(0.64, 0.96, 0.8)`, `s > 0`, and the linear render removes some of
   its real colour. A developed render has the same flaw, but there it whitens a highlight the
   shoulder has already compressed. Here it feeds a merge or a DNG as wrong colour data. The test
   author worked around it ("Dim enough that the vignetting correction keeps every pixel below the
   clip band", 0.25 scale). Options: (a) accept it and write it into ADR 064 section 2 as a known
   limitation; (b) take the clip signal from the source before the lens gain (would also change
   ADR 061 and need a new GPU input); (c) divide the signal's input by the lens's vignetting gain
   at that pixel. This is for the architect to decide, not a blocker for L1.

3. **Low: `RenderDevice::develop`'s contract is now false for a linear request.**
   `include/RenderDevice.h` still says "The result on the host, as ::arraw::develop would give
   it", but `GpuRenderDevice` returns the working tag and relies on `Renderer` to fix it. Either
   document the exception there (as `Renderer.h` now does) or fix it as in 1(b).

4. **Low: a new public mutator, `ImageBuffer::setEncoding`.** The plan does not ask for one. It
   lets any library user retag samples without converting them, which the public type did not
   allow before. Only `Develop.cpp` and `Renderer.cpp` use it. Options: keep it and say in the
   brief that it does not convert (it does, in its details); make it private with a core-only
   friend or accessor; or build the tagged buffer by moving storage through a private constructor.

5. **Low: `sample()` with a linear request is neither refused nor documented.** `sample` plans
   with the request as given, so a tap on the linear chain returns camera values encoded into the
   tap's encoding (`Tap::CurveInput` would treat them as perceptual working values). Refuse it like
   the checkpoint verbs, or say in `Develop.h` what it returns.

6. **Low (test gap): the `planFor(const Photo&, …)` overloads' linear branch is untested.** They
   resolve the block from `photo.metadata().encoding`, not from decoded pixels, and D-steps export
   through them. One plan-level check (rendering, pointwise toWorking, effects default, JPEG
   refused) would cover it. Also untested: the `Renderer` fallback from a failing device to the CPU
   for a linear request (it is tagged by `arraw::develop`, so this is only a regression guard).

7. **Nit (over-engineering): three helpers for one branch.** `linearPointwiseOf` (optional
   wrapper), `linearPointwiseFor` and `makeLinear` could be one `linearPointwiseFor` called first,
   plus three assignments at the end of each `planFor`. `linearEncodingOf` repeats the
   `CameraNative` check and the "needs a RAW" message. A small shared `cameraOf(encoding)` helper
   would remove the copy.

8. **Nit (Doxygen):** `linearPointwiseFor` and `linearPointwiseOf` have no `@param`. The
   `linearPointwiseFor` sentence "The clip blend is on whatever the shoulder says" reads as if
   the shoulder decides; it means "whatever the shoulder setting". The briefs of `ClipTarget`,
   `Rendering` and `PointwisePlan::clipTarget` ("Where…", "What…") are clauses rather than noun
   forms, though the headers already use that style elsewhere.

9. **Nit (size):** about 950 lines with the test file, against the planned ~550. The test file
   accounts for most of the difference and is proportionate. No action needed.

Tests against the plan's list: everything listed is there, including the two Review-resolution
details (noise reduction off and no pixel in the band for the first test; Filmic Highlights 0 for
the re-develop identity) and the `[gpu]` parity case with blown pixels and three Exposures. The
GPU renderer retag test is a good addition.
