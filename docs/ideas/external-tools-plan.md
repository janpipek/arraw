# External tools for panoramas and focus stacking — proposal

Status: proposal; decisions taken 2026-12-19 and 2026-12-20 (below). Each step gets its own
detailed plan before code. **Order (user, 2026-12-19):** the hook sits on the shared export layer
of `architecture-roadmap.md` step (b), so step (b) is built first
([export-batch-plan.md](export-batch-plan.md), ADR 062; done). **Order (user, 2026-12-20):** the
linear round trip (steps 2 and 3, [linear-dng-plan.md](linear-dng-plan.md), ADR 064) comes
before the hook's frame recipe, and the hook (steps 1 and 4,
[external-tools-hook-plan.md](external-tools-hook-plan.md), ADR 063) is built on it. "The hook
first, with 16-bit TIFF" is withdrawn. The hook plan's "Step order" interleaves both plans.

## Why

The user wants panorama stitching and focus stacking. `docs/desired-features.md` ("What it
is not") says Arraw does not do panoramas, HDR merging or layered compositing. The engine
keeps that stance: Arraw hands the frames to external tools and imports the result.

## Decisions (user, 2026-12-19)

| Question | Answer |
|---|---|
| Scope | **Compositing stays outside the engine.** Arraw exports, runs an external tool and imports the result. |
| What the hook offers | **Built-in presets plus user command templates.** |
| Built-in presets | **Hugin** (panoramas) and **`align_image_stack` + `enfuse`** (focus stacking). Helicon Focus, Zerene Stacker and others go through custom commands. |
| Front ends | **Library (application layer), CLI and app.** Python follows when its binding catches up. |
| Result | **Imported automatically** next to the sources. 2026-12-20: its format follows the frame mode; linear frames give a linear DNG, opened like a raw, so the base look applies to the result. |
| Settings applied per frame | **Lens corrections and noise reduction.** Everything else (white balance, exposure, tone, colour, geometry, spots, local edits) is left for the result. (Linear mode; 2026-12-20.) |
| Result format | **Linear DNG, written with libtiff** (tags written by hand); now, not eventually (2026-12-20). |
| Linear TIFF and linear DNG | **Ordinary export formats** too, not only internal to the hook. |
| Order | ~~The hook first, with today's 16-bit TIFF export.~~ Withdrawn 2026-12-20: **the linear round trip first** (linear camera-space export and linear DNG), then the hook's frame recipe and the rest of the hook. |
| Platforms | **Linux first; Windows and macOS best effort**, with configurable tool paths. |
| White balance and exposure of the frames | **The reference frame's for every frame** (the current shot), so seams and stack slices match. 2026-12-20: exposure is matched by each frame's **capture EV difference** from the reference (shutter, aperture, ISO), a plain gain on linear data, on top of the reference's Exposure; a frame without that metadata fails preflight. |
| Frame modes | 2026-12-20. **original** (the files unchanged), **ignore settings** (rendered at defaults), **apply settings** (rendered with each shot's settings, the "Edit in…" case), **linear** (merge-ready camera-space frames). Each tool declares a default and the modes it accepts; the built-in presets are linear only. |
| Running a template | **An argument vector**, not a shell. Each placeholder expands to separate arguments; longer pipelines go into a script the user writes. |
| Where presets and templates live | **`external-tools.json` in the configuration directory**, versioned like export presets (ADR 051, ADR 054). The built-in presets are defined in code. |
| Tests | **Small TIFFs in `tests/` and a fake tool script** for the unit tests. Tests with the real tools skip when Hugin or enfuse is missing. Linux CI installs `hugin-tools`, `enblend` and `enfuse`. (Refined in the hook plan: a compiled `arraw-fake-tool` instead of a script, frames generated at test time instead of committed TIFFs, and `ARRAW_REQUIRE_MERGE_TOOLS=1` on CI.) |
| Focus peaking (viewer overlay) | Not part of this. It was a misunderstanding of "focus stacking" and is already in `parked-ideas.md`. |

## Steps

### 1. The external-tool hook (done, 2026-12-23; CI has not run it yet)

Detailed plan: [external-tools-hook-plan.md](external-tools-hook-plan.md) (steps B0 to B11, with
B4b, B7a/B7b/B7c, B10b and the contingent B11b), after step (b)'s
[export-batch-plan.md](export-batch-plan.md) (A1 to A14, done). Its frame recipe (B4) and
everything after it come after steps 2 and 3 (user, 2026-12-20). The heading said "with 16-bit
TIFF" until 2026-12-20; that ordering is withdrawn.

- Hands the selected shots to the tool in one of four frame modes (user, 2026-12-20): the
  original files, rendered at defaults, rendered with each shot's settings (16-bit Adobe RGB
  TIFF), or linear camera-space frames. In linear mode lens corrections and noise reduction
  come from each shot's settings, white balance is the reference frame's (the current shot) on
  every frame, and exposure is matched by each frame's capture EV difference from the
  reference, on top of the reference's Exposure.
- Runs the tool as a subprocess, with progress, cancellation and the tool's log kept.
  Hugin and enblend/enfuse are GPL and Arraw is GPLv3, so licences are no problem. A
  separate process still keeps the tools optional.
- Command templates use placeholders such as `{inputs}`, `{output}` and `{workdir}`.
  Built-in presets are multi-step templates; custom ones may be a single command or a
  script.
- Imports the result next to the sources: a linear DNG from linear frames (step 3), whatever
  the tool writes from the other modes.
- Places the result beside the first source (`IMG_1234-pano.dng`, `IMG_1234-stack.dng`)
  and records its sources in its sidecar.
- Lives in the library's application layer (`architecture-roadmap.md`), so the CLI and
  app share it.
- Is the multi-input sibling of the "Edit in…" round trip in `parked-ideas.md` (External
  editors), so the two should share the command templates, the tool detection and the
  result handling.

Panorama preset:
`pto_gen` → `cpfind` → `autooptimiser` / `pano_modify` → `nona -r hdr` →
`enblend --blend-colorspace=identity`.
Hugin's lens correction is turned off because Arraw has already applied it.

Focus-stacking preset:
`align_image_stack -l -m` (corrects the magnification change between frames, i.e. focus
breathing) → `enfuse --exposure-weight=0 --saturation-weight=0 --contrast-weight=1
--contrast-edge-scale=0.3 --blend-colorspace=identity --hard-mask`. These sketches are
illustrative; the hook plan's "Built-in templates" are authoritative.

Alternatives considered: OpenCV `cv::Stitcher` linked as a library (weaker, heavy), and
writing our own stitcher or stacker (out of scope).

### 2. Linear camera-space export (done, 2026-12-21)

Detailed plan: [linear-dng-plan.md](linear-dng-plan.md) (L1 to L7), before the hook's B4.

A new export mode: demosaiced, linear, in camera space, 16-bit or float TIFF, with no tone
curve or output transform. It is useful on its own for other tools.

What the code lacks today (verified): `ImageExport` writes through `QImage`, at 8 or
16 bits only (`src/core/ImageExport.cpp:84`). It has no float output, no linear or
camera-space export, and no way to skip the tone curve and output transform. Writing
float TIFF probably means libtiff rather than `QImage`.

### 3. Linear DNG (done, 2026-12-21)

Detailed plan: [linear-dng-plan.md](linear-dng-plan.md) (D0 to D3, and the optional D4), before
the hook's B4. That plan writes one `ColorMatrix1` (D65) derived from the matrix arraw already
keeps, and a 16-bit integer DNG; see its decisions.

The stitched or stacked image is written as a linear DNG (PhotometricInterpretation =
LinearRaw), with the colour matrices, as-shot white balance and EXIF of the source frames.
Arraw then opens it like any raw, so white balance, exposure and highlight latitude still
apply to the whole result. LibRaw already reads linear DNGs, and other raw editors open
them too.

Written with libtiff: a TIFF plus about a dozen tags (DNGVersion, ColorMatrix1/2,
CalibrationIlluminant1/2, AsShotNeutral, BaselineExposure, …). vcpkg already pulls in
libtiff for Qt's TIFF plugin, but core would now link it directly. The Adobe DNG SDK was
rejected as too heavy, and float TIFF or EXR with a sidecar as readable only by Arraw.

Linear DNG is also an ordinary export format for a single shot.

### 4. The presets on linear data (done, 2026-12-23; CI has not run the real-tool tests yet)

Folded into the hook (2026-12-20): the built-in presets are linear only from the start
(external-tools-hook-plan.md, "Built-in templates" and "Real tools on linear data", B7b, B11,
B11b). What was planned:
- Hugin with gamma = 1 and float output (`nona -r hdr`); its exposure and vignetting
  optimisation off or kept linear.
- `enfuse` on linear data. For 16-bit frames the result stays linear because blending is
  pinned to identity space (`--blend-colorspace=identity`, for `enblend` too); float frames are only
  approximately linear (ADR 063 section 4). Neither comes from `--hard-mask`,
  which is binary only at the finest pyramid level. **To verify:** enfuse measures contrast
  on the data it gets, and that may be less reliable on linear data than on gamma-encoded
  data. Tested on a synthetic stack on Linux CI (B11), with fallbacks named in the hook plan.
  **Result (B11):** on a synthetic stack with Gaussian-blurred out-of-focus bands, the result
  keeps 85 to 103 % of the sharp frame's fine detail (Laplacian energy) per band, against 0.5 % in
  the blurred frames; the default contrast window gives 82 to 100 %, and
  `--contrast-edge-scale=0.3` (in the template) adds 2 to 4 points. The criterion is 0.81 (90 % for
  an even mix; about 81 % of the pixels under `--hard-mask`). On the bottom band, the weakest,
  `--gray-projector=l-star` changes nothing (0.874 either way) and gamma-encoded frames are no
  better (0.847), so linear data does not cause its shortfall.

## Open questions

None for the proposal; the 2026-12-19 and 2026-12-20 rounds answered them. The questions the
detailed plans raise are listed at the end of `external-tools-hook-plan.md` (all of them) and
`linear-dng-plan.md` (its own).

Open, not a blocker: why the bottom band of the focus stack keeps less detail (85 %) than the
others (see ADR 063); it is not linear data (gamma-encoded frames and `l-star` do not help).
