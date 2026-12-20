# External tools for panoramas and focus stacking — proposal

Status: proposal; decisions taken 2026-12-19 (below). Each step gets its own detailed
plan before code. **Order (user, 2026-12-19):** the hook sits on the shared export layer of
`architecture-roadmap.md` step (b), so step (b) is built first
([export-batch-plan.md](export-batch-plan.md), ADR 062), then step 1 below
([external-tools-hook-plan.md](external-tools-hook-plan.md)).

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
| Result | **Imported automatically** next to the sources, with default settings. |
| Settings applied per frame | **Lens corrections and noise reduction.** Everything else (white balance, exposure, tone, colour, geometry, spots, local edits) is left for the result. |
| Result format (eventually) | **Linear DNG, written with libtiff** (tags written by hand). |
| Linear TIFF and linear DNG | **Ordinary export formats** too, not only internal to the hook. |
| Order | **The hook first, with today's 16-bit TIFF export.** The linear round trip comes later. |
| Platforms | **Linux first; Windows and macOS best effort**, with configurable tool paths. |
| White balance and exposure of the frames | **The reference frame's for every frame** (the current shot), so seams and stack slices match. |
| Running a template | **An argument vector**, not a shell. Each placeholder expands to separate arguments; longer pipelines go into a script the user writes. |
| Where presets and templates live | **`external-tools.json` in the configuration directory**, versioned like export presets (ADR 051, ADR 054). The built-in presets are defined in code. |
| Tests | **Small TIFFs in `tests/` and a fake tool script** for the unit tests. Tests with the real tools skip when Hugin or enfuse is missing. Linux CI installs `hugin-tools`, `enblend` and `enfuse`. |
| Focus peaking (viewer overlay) | Not part of this. It was a misunderstanding of "focus stacking" and is already in `parked-ideas.md`. |

## Steps

### 1. The external-tool hook, with 16-bit TIFF

Detailed plan: [external-tools-hook-plan.md](external-tools-hook-plan.md) (steps B0 to B11),
after step (b)'s [export-batch-plan.md](export-batch-plan.md) (steps A1 to A14).

- Exports the selected shots with today's export (16-bit TIFF, wide gamut). Lens
  corrections and noise reduction come from each shot's settings; everything else goes
  out at defaults, except white balance and exposure, which are the reference frame's
  (the current shot) on every frame.
- Runs the tool as a subprocess, with progress, cancellation and the tool's log kept.
  Hugin and enblend/enfuse are GPL and Arraw is GPLv3, so licences are no problem. A
  separate process still keeps the tools optional.
- Command templates use placeholders such as `{inputs}`, `{output}` and `{workdir}`.
  Built-in presets are multi-step templates; custom ones may be a single command or a
  script.
- Imports the result next to the sources. TIFFs already open (`ImageImport`).
- Places the result beside the first source (`IMG_1234-pano.tif`, `IMG_1234-stack.tif`)
  and records its sources in its sidecar.
- Lives in the library's application layer (`architecture-roadmap.md`), so the CLI and
  app share it.
- Is the multi-input sibling of the "Edit in…" round trip in `parked-ideas.md` (External
  editors), so the two should share the command templates, the tool detection and the
  result handling.

Panorama preset:
`pto_gen` → `cpfind` → `autooptimiser` / `pano_modify` → `nona` → `enblend`.
Hugin's lens correction is turned off because Arraw has already applied it.

Focus-stacking preset:
`align_image_stack -m` (corrects the magnification change between frames, i.e. focus
breathing) → `enfuse --exposure-weight=0 --saturation-weight=0 --contrast-weight=1
--hard-mask`.

Alternatives considered: OpenCV `cv::Stitcher` linked as a library (weaker, heavy), and
writing our own stitcher or stacker (out of scope).

### 2. Linear camera-space export

A new export mode: demosaiced, linear, in camera space, 16-bit or float TIFF, with no tone
curve or output transform. It is useful on its own for other tools.

What the code lacks today (verified): `ImageExport` writes through `QImage`, at 8 or
16 bits only (`src/core/ImageExport.cpp:84`). It has no float output, no linear or
camera-space export, and no way to skip the tone curve and output transform. Writing
float TIFF probably means libtiff rather than `QImage`.

### 3. Linear DNG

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

### 4. The presets on linear data

The presets switch to linear export and DNG output:
- Hugin with gamma = 1 and float output; its exposure and vignetting optimisation off or
  kept linear.
- `enfuse` on linear data. With `--hard-mask` it mostly picks each pixel from one frame,
  so the result stays linear. **To verify:** enfuse measures contrast on the data it
  gets, and that may be less reliable on linear data than on gamma-encoded data. Test
  this on a real stack.

## Open questions

None for the proposal; the 2026-12-19 round answered them. The questions the detailed plans
raise are listed at the end of `export-batch-plan.md` and `external-tools-hook-plan.md`.
