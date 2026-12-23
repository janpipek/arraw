# Linear camera-space export and linear DNG (external tools steps 2 and 3) — plan

Status: implemented (L1 to L7, D0 to D3; D4 parked), accepted by the user 2026-12-23; proposed 2026-12-20, branch `external-tools`; review findings of the same day resolved
(section "Review resolution"). This is the detailed plan of steps 2 and 3 of
[external-tools-plan.md](external-tools-plan.md). It is built on the shared export layer of
[export-batch-plan.md](export-batch-plan.md) (A1 to A14, done, ADR 062). **Order (user,
2026-12-20):** the linear round trip comes before the hook's frame recipe, so these steps run
before B4 of [external-tools-hook-plan.md](external-tools-hook-plan.md), whose linear frames and
DNG result they provide. The full order of both plans is in the hook plan's "Step order". The
decision record will be ADR 064 (drafted with this plan, reviewed in B0).

Out of scope: float DNG, compressed DNG (lossless JPEG), honouring `BaselineExposure` when arraw
opens a DNG, a camera profile (DCP) or ICC profile for camera space, and Python beyond the new
fields and values of the existing bindings (L7).

## Why

The external tools merge frames, and the Lightroom model merges before any profile or look:
the tools get linear camera data and the result is a raw that is developed afterwards, so white
balance, exposure, highlight latitude and the base look apply to the whole result. The user also
wants linear TIFF and linear DNG as ordinary export formats (2026-12-19), for other tools.

## Decisions

From the user (2026-12-19 and 2026-12-20). Proposals from the architect are *(proposed)*; the
open questions at the end ask about the ones that change behaviour.

| Question | Answer |
|---|---|
| Order | User, 2026-12-20. Linear export and linear DNG come before the hook's frame recipe (B4). |
| Linear export | User. Demosaiced, linear, in the camera's own space, 16-bit or float TIFF, no tone curve, no base look, no output transform. An ordinary export format too. |
| Linear DNG | User. PhotometricInterpretation LinearRaw, with the colour matrix, the as-shot neutral and the EXIF of the source. Written with **libtiff**, tags by hand. arraw opens it like any raw. An ordinary export format too. |
| What a linear render applies | *(proposed)* The shot's noise reduction, lens corrections, spots, white balance (as camera-channel gains), Exposure (as a gain), orientation, rotation and crop, and the requested size. Nothing of the chain after Exposure: no camera matrix, base look (gain or curve), tone, Presence, curves, shoulder, colour controls, local adjustments or effects, and no output sharpening. The hook's frames reset everything but lens and noise reduction before that (hook plan, B4). |
| Blown pixels | *(architect, review finding 1)* The linear render **neutralises** them: the ADR 061 clip signal `s` of the source blends the white-balanced camera values toward their largest channel, `c + s·(max(c) − c)`, instead of toward white. A blown pixel then carries no white-balance cast into a merge or a DNG, and reads back clipped (all channels at 1) whenever the Exposure gain is 1 or more. Below a gain of 1 it reads back neutral at the gain and the clip signal no longer finds it (section "The DNG"). |
| Where linear lives in the pipeline | *(proposed)* A field of the render request, `RenderRequest::rendering` (`Developed`, `LinearCamera`), resolved in `planFor`: the pointwise block becomes the white balance and Exposure gains in camera space and the effects block is emptied. Both backends run the plan unchanged. The result is tagged `CameraNative`, its `appliedMultipliers` the gains now in the pixels. |
| Linear TIFF | *(proposed)* RGB, 16-bit integer or 32-bit float (IEEE), alpha only when the pixels have transparency, uncompressed, no ICC profile, EXIF `ColorSpace` = uncalibrated (65535), capture metadata as ADR 032 selects. Exposure is baked in. A 16-bit file clips what Exposure lifts above 1. |
| Linear DNG | *(proposed)* One IFD, 16-bit integer, uncompressed, three samples, `WhiteLevel` 65535, `BlackLevel` 0. Camera values **before** white balance: the writer divides out `appliedMultipliers` and records their reciprocal as `AsShotNeutral`. One `ColorMatrix1` with `CalibrationIlluminant1` D65, derived from `CameraNative` so that LibRaw reads back the same `rgb_cam` and `pre_mul` (section "The colour matrix"). `BaselineExposure` from the export options (0 for an ordinary export). EXIF through the existing exiv2 embedding. |
| Exposure in an ordinary DNG export | *(architect, was open question 4)* Baked in, as for the TIFF, so the file opens in arraw as bright as the shot was exported. `BaselineExposure` 0. A positive Exposure clips above white; a negative one leaves blown areas neutral grey instead of white on reopening (section "The DNG"). It does not give "the same picture": the base look, tone, colour and masks are not in the file, and reopening applies the RAW default colour noise reduction again (exports write no sidecar, ADR 062). |
| Float DNG | *(proposed)* Not now. arraw decodes every raw to 16-bit integers and clips at white (`RawImport.cpp:184`–`:187`), and LibRaw rescales float DNGs by their content (`convertFloatToInt`), so a float DNG would give no headroom through arraw and would break ADR 005's rule against content-dependent scaling. |
| Linear of a non-RAW | *(proposed)* Refused per file with a new `ExportProblem::NeedsRaw`: a JPEG or TIFF has no camera space. |
| A destination that moves a sidecar | *(architect, review finding 4; widened from "DNG beside its RAW")* By `sidecarPath` (`Sidecar.h:192`) a new file changes the sidecar name of an image of the same stem (case-insensitively) in its folder when that image is not a RAW, or when both are RAWs; the image then loses its settings, and a new RAW adopts its old `<stem>.xmp`. Such a destination is in the way, **for every format**: preflight reports `PreflightState::MovesSidecar`; under `DuplicateNames::Number` it is numbered (`IMG_1234_2.dng`), otherwise the file fails with `ExportProblem::DestinationMovesSidecar`. A JPEG written beside its RAW (the common RAW+JPEG case) is not in the way, but a same-stem TIFF, PNG or JPEG already in the folder is, sidecar or not. This also closes a gap of today's exports: a TIFF export of `IMG_1234.jpg` beside it detaches the JPEG's settings. The rule as worded is wider than `sidecarPath` requires; see the note under D3. |
| Settings and tokens | *(proposed)* `ExportSettings::linear` and `ExportSettings::floatSamples`, `ImageFileFormat::Dng`. Presets file: `"format": "dng"`, `"encoding": "camera-linear"`, `"bitDepth": 32`. Each is a new value of an existing key, so an older arraw lists such a preset as unusable rather than exporting it wrongly, and the version stays 1 (ADR 054). |
| Front ends | *(proposed)* CLI `export --format dng`, `--encoding camera-linear`, `--bit-depth 32`; the export dialog's format, colour and depth lists; Python's `ExportSettings`, `ImageFileFormat.DNG`, `RenderRequest.rendering` and `save`. |
| libtiff | User: libtiff. *(proposed)* Linked PRIVATE to core, version 4.5 or newer for per-handle error handlers, opened only through `TIFFOpenExt`, `TIFFOpenWExt` (Windows) and `TIFFClientOpenExt`, so errors during opening reach the handle's handler too. It also reads the tools' results (LZW, tiles, separate planes, float), which a hand-written writer would not. |

## What the code does today (verified)

- **The decode.** LibRaw is asked for camera space (`output_color = 0`, `RawImport.cpp:154`),
  linear 16-bit, the as-shot white balance applied (`use_camera_wb`, `:168`), highlights clipped
  (`highlight = 0`, `:187`). So a decoded RAW holds camera RGB times `appliedMultipliers`, clipped
  at 1 per channel. `CameraNative` (`include/ColorEncoding.h`) carries `toWorking` (= sRGB-to-working
  times LibRaw's `rgb_cam`, `RawImport.cpp:216`), `daylightScale` (LibRaw's `pre_mul` before
  scaling), `asShotMultipliers` and `appliedMultipliers`.
- **White balance** is a gain in camera space relative to the applied one:
  `colorMatrixFor` = `toWorking × diag(whiteBalanceDelta)` (`ColorSettings.cpp:25`–`:61`).
- **The plan** (`ProcessingPlan.h`): Denoise → Lens → Spots → Pointwise → Geometry → Resize →
  Effects. `PointwisePlan::toWorking` holds white balance, the matrix and the base look's
  baseline gain (`applyBaseLook`, `ProcessingPlan.cpp:79`); Exposure is a scalar in `TonePlan`;
  everything after is a flag that is off when neutral (`developPixel`, `PointwisePlan.h:343`).
  A neutral pointwise block is the identity times `toWorking`. Both backends plan through
  `planFor(source, state, lens, request)` (`Develop.cpp:372`, `GpuDevelop.cpp:501`–`:600`), and
  the device stores RGBA32F only (`GpuContext.cpp:652`).
- **The result tag.** `runPointwise` makes its result in `workingEncoding` (`Develop.cpp:113`);
  `Renderer::develop` returns what the device read back (`Renderer.cpp:46`).
- **The output transform** is in `exportImage` (`encodedForOutput`, `ImageExport.cpp:274`), which
  writes through `QImageWriter` (`:292`), 8 or 16 bits only (`:85`).
- **Metadata** is embedded by exiv2 into the encoded bytes in memory (`embedMetadata`,
  `MetadataEmbedding.cpp:260`–`:330`), for any format exiv2 opens, TIFF included. It sets
  Orientation 1, the pixel dimensions, `ColorSpace` and Software.
- **libtiff:** the headers are in the dependency lists since 7a527a2 and installed in the
  container (4.7.0); only the CMake link is missing. On Windows vcpkg builds the `tiff` port for
  Qt's TIFF plugin (`qtimageformats[core,tiff]`, `docs/development.md:54`); `tiff` is now listed
  explicitly.
- **LibRaw 0.21.5** reads uncompressed 16-bit LinearRaw DNGs with one IFD, `DNGVersion`,
  `UniqueCameraModel`, `ColorMatrix1`, `CalibrationIlluminant1`, `AsShotNeutral`, `WhiteLevel`
  and an EXIF IFD: the committed fixtures prove it (`tests/fixtures/make_raw_fixtures.py`,
  `linear-32x24-*.dng`). arraw opens a DNG as a RAW (`rawimport::openedRawExtensions`).
- **Settings:** `ExportSettings` has `format`, `encoding`, `sixteenBit` (`include/ExportSettings.h`);
  the presets file stores `format`, `encoding`, `bitDepth` and marks an unknown value unusable
  (`ExportPresetsJson.cpp:53`–`:72`). Python binds `ImageFileFormat` (`BindPhoto.cpp:329`) and
  `save` (`:963`).

## The design in one page

```
include/Develop.h        Rendering {Developed, LinearCamera}; RenderRequest::rendering
src/core/ProcessingPlan  planFor: LinearCamera -> pointwise = camera gains, effects = {}
                         linearEncodingOf(encoding, state) -> CameraNative (gains now applied)
src/core/Develop.cpp,    the result of a LinearCamera render is tagged linearEncodingOf(...)
  Renderer.cpp
src/core/TiffSupport     libtiff handle, memory output, per-handle errors (private)
src/core/LinearTiff      writeLinearTiff(image, options) -> bytes; readLinearTiff(path, encoding)
src/core/LinearDng       writeLinearDng(image, options) -> bytes; dngColorMatrixOf(CameraNative)
include/ImageExport.h    ImageFileFormat::Dng; ExportOptions::bitDepth 32, baselineExposure;
                         exportImage dispatches a camera-native image to the linear writers
include/ExportSettings.h linear, floatSamples; tokens "dng", "camera-linear", 32
include/ExportBatch.h    ExportProblem::NeedsRaw, DestinationMovesSidecar;
                         PreflightState::MovesSidecar
```

### What a linear buffer is

An `ImageBuffer` in `CameraNative` encoding, RGBA float from the render, upright (no pending
orientation), holding camera RGB times the encoding's `appliedMultipliers`, times the Exposure
gain. `toWorking`, `daylightScale` and `asShotMultipliers` are the source's. This is the same
contract a decoded RAW has today, so a linear buffer can be developed again, written, or turned
into a DNG without any other description.

`linearEncodingOf(encoding, state)` gives that encoding: the source's `CameraNative` with
`appliedMultipliers = withGreenAtOne(applied × whiteBalanceDelta)`. Exposure is not in it: it is
a scalar, and a raw's encoding has no place for one.

### The linear plan

`planFor(source, state, lens, request)` with `request.rendering == LinearCamera`:
- refuses a source that is not `CameraNative` (`std::invalid_argument`, "a linear render needs a
  RAW"), which exportPhoto maps to `ExportProblem::NeedsRaw`;
- keeps `denoise`, `lens`, `spots`, `geometry`, `resize` and `decode` as they are;
- sets `pointwise` to a default block with `toWorking = exposureGain × diag(whiteBalanceDelta)`
  (no camera matrix, no base-look gain), so `developPixel` is one multiply; local adjustments,
  Presence, the curves, the shoulder (knee at infinity) and the colour controls are off;
- sets the clip blend (`clipBandLow`, ADR 061) with a new target, `PointwisePlan::clipTarget =
  LargestChannel` (default `White`): in the blend's place, `neutralizeClipped` moves the colour
  toward its largest channel, `c + s·(max(c) − c)`, with the same `s` from the source. The blend
  is scale-invariant, so it does not matter that the Exposure gain came first. Pixels whose least
  channel is more than 1 EV below the clip are untouched;
- sets `effects` to the default (no vignette, no grain);
- leaves `rendering` in the plan, so the digest and checkpoint keys follow it.

The CPU `develop` and `Renderer::develop` tag the result with `linearEncodingOf`. The device's
own result is retagged by `Renderer`. `arraw-gpu` changes only for the clip target: one field in
`GpuPointwiseBlock` (`GpuPlan.{h,cpp}`) and the branch in `develop.frag` beside the existing clip
blend, which `developPixel` mirrors (ADR 011). `developUntil` and `resumeFrom` refuse
`LinearCamera` for now (`std::invalid_argument`): no front end checkpoints a linear render.

### The colour matrix

LibRaw turns a DNG's `ColorMatrix1` (XYZ to camera, `cam_xyz`) into its `rgb_cam` and `pre_mul`
in `cam_xyz_coeff`: `cam_rgb = cam_xyz × xyz_rgb` (LibRaw's sRGB-to-XYZ D65 constant), each row
divided by its sum (`pre_mul[i] = 1 / sum`), and `rgb_cam` the inverse of the normalised matrix.
arraw keeps exactly what that needs (ADR 007): `R = workingToSrgb × toWorking` is `rgb_cam`, and
`daylightScale` is `pre_mul`. So

```
N = R⁻¹                      (rows sum to 1: it is LibRaw's normalised cam_rgb)
C = diag(1 / daylightScale) × N
ColorMatrix1 = C × xyz_rgb⁻¹
```

and LibRaw reads back `pre_mul = daylightScale` and `rgb_cam = R`, up to the precision of the
SRATIONALs. `xyz_rgb` must be LibRaw's own constant (`LibRaw_constants::xyz_rgb`,
`libraw_internal.h:72`; 0.412453, 0.357580, …), not arraw's `xyzToSrgb`, which differs in the
fourth decimal. The DNG's neutral and the white balance then read back as the source's.

### The DNG

| Tag | Value |
|---|---|
| NewSubfileType | 0 |
| ImageWidth, ImageLength | the image's |
| BitsPerSample | 16, 16, 16 |
| Compression | 1 (none) |
| PhotometricInterpretation | 34892 (LinearRaw) |
| Make, Model | the source's (exiv2 copies them with the capture group; the writer sets them when known) |
| Orientation | 1 |
| SamplesPerPixel, PlanarConfiguration | 3, 1 (contiguous) |
| Strips | libtiff's default strip size |
| Software | `arraw <version>` |
| DNGVersion, DNGBackwardVersion | 1.4.0.0, 1.1.0.0 |
| UniqueCameraModel | `"<Make> <Model>"`, or `"arraw linear"` when unknown |
| ColorMatrix1 | section above, SRATIONAL with a denominator of 10⁶ |
| CalibrationIlluminant1 | 21 (D65) |
| AsShotNeutral | `1 / A′` with `A′ = appliedMultipliers`, green 1 |
| BaselineExposure | `ExportOptions::baselineExposure` |
| WhiteLevel, BlackLevel | 65535, 0 |
| ExifIFD | exiv2, through `embedMetadata` |

Pixels: `round(clamp(v × min(A′) / A′[c] × alpha, 0, 1) × 65535)`. LibRaw applies the
as-shot multipliers divided by their **smallest** (`scale_colors` with `highlight = 0`), while
arraw normalises them by green; the factor `min(A′)` makes the re-decode give back exactly `v`
whatever channel is smallest, and never stores more than `v`. For a camera whose green multiplier
is the smallest, which is the usual case, it is 1. (The source decode has the same scalar
mismatch today: a camera whose smallest multiplier is not green decodes brighter by `1/min` than
arraw assumes. That is harmless, since it is a constant exposure offset per file.)

Blown pixels. A decoded clipped channel is 1. The linear render neutralised the blown pixel to
`max(D)·g`, with `D` the white-balance delta (green 1, so `max(D) ≥ 1`) and `g` the Exposure gain.
- With `g ≥ 1` every channel reads back at or above LibRaw's clip, so at 1, and the clip signal
  (ADR 061) finds it: blown stays white. This covers As Shot, any custom white balance, and
  Exposure 0 or more.
- With `g < 1` (a negative Exposure in an ordinary export; frames brighter than the darkest in
  the hook) it reads back neutral at `g·max(D)`, below the clip band once `g ≤ 1/2`, so the clip
  signal does not find it and the develop renders it light grey without a cast (the shoulder's
  ADR 010 behaviour) rather than white. Accepted and documented (ADR 064, ADR 063): a 16-bit DNG
  has no value above white to carry "this was clipped".

Transparent pixels become black (LinearRaw has no alpha).

### Reading a tool's TIFF

`readLinearTiff(path, encoding)` reads what Hugin, `enblend` and `enfuse` write: 8 or 16-bit
unsigned or 32-bit float samples, 3 or 4 of them (an extra sample is alpha), contiguous or
separate planes, strips or tiles, any compression the linked libtiff decodes. It applies no
colour conversion and ignores an ICC profile, and returns RGBA float in the given encoding (the
reference frame's linear one), with straight (unassociated) alpha: an `ExtraSamples` value of 1
(associated, premultiplied) is divided out where alpha is above 0; 2 (unassociated) and 0
(unspecified) are taken as they are; three samples give alpha 1. Unsupported layouts (palette,
1-bit, CMYK, YCbCr, signed) throw with the reason.

## Steps

The conventions of `export-batch-plan.md` apply: the build and both suites, `just format-check`,
a review, then a commit. Each step is independently buildable. The steps run in the order listed;
the hook plan's "Step order" says where they sit between its own steps.

### L1. Linear camera-space rendering (risky: colour science and both backends)

- `include/Develop.h`: `enum class Rendering {Developed, LinearCamera}`;
  `RenderRequest::rendering` (default `Developed`). The documentation of `develop` and of
  `RenderRequest` says what a linear render applies and what it is tagged.
- `src/core/ProcessingPlan.{h,cpp}`: the linear plan above; `ProcessingPlan::rendering`;
  `linearEncodingOf(const ColorEncoding&, const DevelopState&) -> CameraNative` (private header).
  `whiteBalanceDelta`, today in an anonymous namespace of `ColorSettings.cpp`, moves to a private
  header so both use it.
- `src/core/PointwisePlan.h`, `src/core/TonePlan.h`: `ClipTarget {White, LargestChannel}`,
  `PointwisePlan::clipTarget` (part of `==`, so the digest follows), `neutralizeClipped` beside
  `whitenClipped`.
- `src/gpu/GpuPlan.{h,cpp}`, `src/gpu/shaders/develop.frag`: the clip target in the pointwise
  block's padding and its branch.
- `src/core/Develop.cpp`: tag the result; `developUntil`/`resumeFrom` refuse `LinearCamera`.
- `src/core/Renderer.cpp`: retag the device's result.
- **Tests** (`tests/test_LinearRender.cpp`, `[develop][linear]`; GPU cases in the GPU suite):
  - "A linear render of a RAW with default settings and noise reduction off returns the decoded
    camera values, upright" (a fixture with no pixel in the clip band);
  - "A blown pixel comes out neutral at its largest white-balanced channel times the Exposure
    gain; a pixel more than 1 EV below the clip is untouched";
  - "White balance is a camera-channel gain, and appliedMultipliers says which";
  - "Exposure is a plain gain: +1 EV doubles every value";
  - "Tone, curves, base look, colour, masks, vignette and grain change nothing";
  - "Noise reduction, lens corrections, spots, crop and resize apply as in a developed render";
  - "A linear render of a JPEG is refused";
  - "The linear render is tagged CameraNative, and developing it with the linear base look and
    nothing else equals developing the source with the same white balance, Exposure, lens and
    noise reduction and the linear base look" (within 1e-5, with Filmic Highlights 0 so that
    neither side blends clipped pixels);
  - "developUntil refuses a linear request";
  - `[gpu]` "The device's linear render equals the CPU's, blown pixels included" (within the
    tolerance the GPU suite uses for the chain);
  - "A developed render is unchanged" (the default clip target is `White`; existing GPU parity
    and clip-signal tests pass as they are).
- Size: about 550 lines. **Risky:** colour semantics and the device path. Use Opus.

### D0. libtiff in the build

- **Prerequisite:** done in 7a527a2 (packages in the dependency lists). **Gate (a check):** the
  workflow runs `pkg-config --exists libtiff-4 && pkg-config --atleast-version=4.5 libtiff-4`
  before D0 and, if it fails, stops with "D0 needs the libtiff 4.5+ headers: rebuild the
  sandbox (`just sandbox-build`)", instead of failing inside CMake. Steps that need no libtiff
  (B5, B6, B7c) may run meanwhile.
- `CMakeLists.txt`: `find_package(TIFF 4.5 REQUIRED)`, `TIFF::TIFF` linked PRIVATE to `arraw`;
  the Windows deploy list already carries `tiff.dll`.
- macOS: the headers come from Homebrew `libtiff`. `docs/development.md` has no macOS list yet, so
  add the package when one is written; this does not block D0.
- `src/core/TiffSupport.{h,cpp}` (private): a `unique_ptr` handle; opening a file (`TIFFOpenExt`,
  `TIFFOpenWExt` on Windows) or a growable in-memory output (`TIFFClientOpenExt`), always with
  `TIFFOpenOptions`; per-handle error and warning handlers
  (`TIFFOpenOptionsSetErrorHandlerExtR`, `…WarningHandlerExtR`) that collect libtiff's messages,
  so a failure, during opening included, throws `std::runtime_error` with them and nothing is
  global (Qt's TIFF plugin may own the global handlers).
- **Tests** (`tests/test_TiffSupport.cpp`, `[tiff]`):
  - "A 16-bit RGB image written to memory reads back the same";
  - "A float RGB image written to memory reads back the same";
  - "A corrupt file fails with libtiff's message, naming the file";
  - "Two threads reading broken files get their own messages".
- Size: about 250 lines.

### L2. Linear TIFF writing

- `include/ImageExport.h`: `ExportOptions::bitDepth` may be 32 for a camera-native image written
  as TIFF; `exportImage` writes a camera-native image without any output conversion, as TIFF only
  in this step (JPEG and PNG refused); sharpening must be 0 for it. The documentation says the
  file has no colour description.
- `src/core/LinearTiff.{h,cpp}` (private): `writeLinearTiff(image, bitDepth) -> QByteArray`,
  RGB or RGBA, through `TiffSupport`; `exportImage` embeds metadata (`EncodedFacts::srgb = false`)
  and commits with `QSaveFile`, as today.
- **Tests** (`test_ImageExport.cpp`, `[export][linear]`):
  - "A camera-native image is written as 16-bit TIFF without conversion";
  - "A camera-native image is written as float TIFF, values above 1 kept";
  - "16-bit clips above 1";
  - "A linear TIFF has no ICC profile and an uncalibrated ColorSpace";
  - "Capture metadata is carried into a linear TIFF";
  - "A camera-native image cannot be written as JPEG or PNG, or sharpened";
  - "A working-encoding image cannot be written with 32 bits".
- Size: about 350 lines.

### L3. Linear TIFF reading

- `src/core/LinearTiff.{h,cpp}`: `readLinearTiff(path, encoding) -> ImageBuffer` as described in
  "Reading a tool's TIFF".
- Test inputs are made by the test with libtiff through `TiffSupport` (no committed binaries):
  LZW, deflate, tiled, separate planes, RGBA, float, 8-bit.
- **Tests** (`tests/test_LinearTiff.cpp`, `[tiff][linear]`):
  - "What writeLinearTiff writes reads back exactly, 16-bit and float";
  - "LZW, deflate, tiles and separate planes read alike";
  - "An extra sample is read as alpha";
  - "Associated alpha is divided out; unassociated alpha is taken as it is";
  - "An ICC profile in the file is ignored: the numbers are taken as they are";
  - "A palette, CMYK or 1-bit file is refused with the reason";
  - "A missing file names the file".
- Size: about 400 lines.

### L4. Linear export settings and the batch

- `include/ExportSettings.h`: `linear`, `floatSamples`; `canonical` (linear: sharpening 0,
  encoding sRGB as a placeholder, JPEG/PNG not linear; float only for linear TIFF); `validate`
  (linear needs TIFF in this step); `requestOf` sets `rendering`; `optionsOf` sets 16 or 32.
  The token `"camera-linear"` is read and written by the settings code next to
  `parseOutputEncoding`, which keeps returning a `NamedEncoding`; `tokenOf(NamedEncoding)` does
  not change.
- `src/core/ExportPresetsJson.cpp`: `"encoding": "camera-linear"` and `"bitDepth": 32`, read and
  written; an older file is read as before.
- `include/ExportBatch.h`, `src/core/ExportBatch.cpp`: `ExportProblem::NeedsRaw`, set when the
  plan refuses a linear render of a non-RAW.
- Fixtures: `tests/fixtures/config/export-presets/v1/linear.json` (new, frozen).
- **Tests** (`test_ExportSettings.cpp`, `test_ExportPresetsJson.cpp`, `test_ExportBatch.cpp`):
  - "A linear TIFF preset is written and read back";
  - "camera-linear with JPEG is not canonical: it becomes a developed JPEG";
  - "Float is kept only for a linear TIFF";
  - "A batch exports a RAW as linear TIFF and fails a JPEG with NeedsRaw";
  - `[versions]` "Every stored version of the presets file is still read" (the new fixture).
- Size: about 450 lines.

### D1. The linear DNG writer (risky: colour science)

- `include/ImageExport.h`: `ImageFileFormat::Dng`; `ExportOptions::baselineExposure` (EV, DNG
  only); `exportImage` writes a camera-native image as DNG and refuses DNG for anything else.
  `suffixOf`, `withSuffix`, `tokenOf` and `parseImageFileFormat` know `dng`.
- `src/core/LinearDng.{h,cpp}` (private): `dngColorMatrixOf(const CameraNative&) -> Matrix3`;
  `writeLinearDng(image, options, makeModel) -> QByteArray` with the tags of "The DNG" through
  libtiff's DNG field definitions, then `embedMetadata`.
- **Tests** (`tests/test_LinearDng.cpp`, `[dng]`):
  - "dngColorMatrixOf gives a matrix LibRaw turns back into the same rgb_cam and pre_mul" (the
    LibRaw maths reimplemented in the test from the formula, and checked on the skewed fixture's
    camera);
  - "A written DNG opened with rawimport has the source's CameraNative and pixels" (one real case
    through LibRaw, so the writer and the test cannot share an error; the wider cases are D2's);
  - "The DNG has the LinearRaw tags, one IFD, 16 bits, three samples";
  - "Values are scaled by min(A′)/A′, and AsShotNeutral is 1/A′ with green 1";
  - "With a red multiplier below green, nothing is clamped and the values stay at or below v";
  - "BaselineExposure is written as given";
  - "Transparent pixels are black";
  - "A working-encoding image cannot be written as DNG".
- Size: about 500 lines. **Risky:** the matrix derivation and the white-balance convention. Use
  Opus.

### D2. A linear DNG reads back as a raw

- Mostly tests; fixes where they fail.
- `src/core/RawImport.cpp`: `use_camera_matrix = 1` set **before** `open_file`, with a comment that
  the embedded DNG matrix depends on it (it is LibRaw's default, so nothing changes; ADR 005 wants
  every parameter set).
- **Tests** (`tests/test_LinearDngRoundTrip.cpp`, `[dng][roundtrip]`):
  - "arraw opens its linear DNG with the source's CameraNative" (toWorking and daylightScale within
    1e-4, asShotMultipliers equal to the written neutral);
  - "Developing the DNG with default settings equals developing the source's linear render with
    default settings" (within 1/4096 per channel, over the fixture DNGs, a Bayer one included);
  - "The as-shot temperature of the DNG is the white balance it was written with";
  - "With As Shot or a custom white balance at Exposure 0, blown pixels read back at 1 in every
    channel and the clip signal finds them";
  - "At Exposure −1 a blown pixel reads back neutral at half, and the clip signal does not find
    it" (the documented limitation);
  - "A camera whose red multiplier is below green reads back at the same values";
  - "The embedded matrix is used because use_camera_matrix is set before opening";
  - "The colour matrix and neutral survive the EXIF embedding" (exiv2 rewrites the file);
  - "A DNG named for a real camera keeps its own matrix" (Make/Model of the Canon EOS 80D sample:
    LibRaw's table must not replace the embedded matrix);
  - "The film strip lists it as a RAW and its thumbnail decodes".
- Size: about 350 lines. Use Opus for the review.

### D3. DNG as an ordinary export

Settled (user, 2026-12-21): the wide `MovesSidecar` rule is kept (any same-stem image blocks the
name, with or without a sidecar; ADR 064 section 6 has the reasons and consequences: CLI JPEG+TIFF
into one folder fails per file, app batches get `_2` names, an older `IMG.tif` beside a RAW makes
`IMG_2.jpg`). Explicit destinations keep their name: the app's single-photo export suggests a safe
name (`suggestedExportPath`) and warns about a typed one that moves a sidecar (`sidecarMovedBy`);
batches number; the CLI fails the file. L6 uses the same helper.

- `include/ExportSettings.h`: DNG is always linear and 16-bit; `canonical` and `validate`; token
  `"dng"`.
- `src/core/ExportPresetsJson.cpp`: `"format": "dng"`.
- `include/ExportBatch.h`, `src/core/ExportBatch.cpp`: `PreflightState::MovesSidecar` and
  `ExportProblem::DestinationMovesSidecar` for **every format** (section "Decisions": an image of
  the same stem in the destination folder that is not a RAW, or a RAW when the destination is a
  DNG); numbering keeps clear of such stems under `DuplicateNames::Number`; `exportPhoto` passes
  the photograph's EXIF source and `baselineExposure = 0`. The documentation of
  `preflightExports` names the rule.
- Fixtures: `tests/fixtures/config/export-presets/v1/dng.json` (new, frozen).
- **Tests** (`test_ExportBatch.cpp`, `test_ExportSettings.cpp`, `test_ExportPresetsJson.cpp`):
  - "A RAW exports as a linear DNG that arraw opens";
  - "A DNG beside a RAW of the same stem is numbered, and the RAW's sidecar name does not change";
  - "A DNG beside a JPEG of the same stem is numbered, and the JPEG keeps its settings";
  - "A TIFF export of a JPEG beside it is numbered" (the gap closed for every format);
  - "A JPEG export beside its RAW keeps the plain name";
  - "Under Refuse, such a destination fails with DestinationMovesSidecar";
  - "A DNG preset is written and read back";
  - "A JPEG source fails with NeedsRaw".
- Size: about 500 lines.

Known limits of the sidecar rule:

- An orphan `<stem>.xmp` (no image left of that stem) is adopted by a new file of that stem.
- The rule looks only at the folder as it is before the batch, so files written earlier in the same
  batch with explicit destinations are not checked against each other.
- An existing destination moves no sidecar name (it is replaced, or refused as a collision), for
  every caller of the rule.

### L5. CLI: linear formats

- `src/cli/ExportCommand.cpp`: `--format dng` (and the `.dng` extension), `--encoding
  camera-linear`, `--bit-depth 32`; help text. `src/cli/ExportPresetCommand.cpp` shows the new
  values.
- `buildArguments` in `src/cli/ExportCommand.cpp` must merge the preset and the given flags into
  an `ExportSettings`, run `canonical` then `validate`, and only then take `optionsOf`/`requestOf`.
  Flags must no longer be written straight into `ExportOptions`. (Review
  `docs/reviews/claude-opus-5-5_2026-12-20_linear-dng-implementation.md`, L4 round 1, finding 1.)
- **Tests** (`test_Cli.cpp`, `[cli][export][linear]`):
  - "A linear preset with --format jpeg writes a developed JPEG";
  - "A linear preset with --encoding display-p3 writes a developed Display P3 file";
  - "--bit-depth 8 or --sharpen N with a linear TIFF is a usage error, or is canonicalised; L5
    decides which and documents it";
  - "export --format dng writes a DNG that arraw opens";
  - "export --encoding camera-linear --bit-depth 32 writes a float TIFF";
  - "--bit-depth 32 without camera-linear is a usage error";
  - "A JPEG input to a DNG export fails that file and exits 1".
- `tests/cli/ExpectExit.cmake`: one case for the usage error.
- Size: about 300 lines.

### L6. App: linear formats in the export dialog

- `src/app/ui/ExportDialog.{h,cpp}`: DNG in the format list; "Camera (linear)" in the colour list,
  for TIFF and forced for DNG; "32-bit float" in the depth list, for linear TIFF only; disabled
  controls say why in a tooltip. `src/app/AppSettings.cpp` keeps the choices.
- **Tests** (`test_ExportDialog.cpp`, `[app][export]`):
  - "DNG forces camera-linear and 16 bits";
  - "32-bit float is offered only for a linear TIFF";
  - "A linear preset applied to the dialog shows its choices".
- Size: about 350 lines.

### L7. Python and docs

- `src/python/BindPhoto.cpp`, `BindExport.cpp`, `arraw/_arraw.pyi`: `ImageFileFormat.DNG`,
  `Rendering`, `RenderRequest.rendering`, `ExportSettings.linear` and `float_samples`, `save` of a
  camera-native image.
- `tests/python/test_linear.py`: a linear render saved as DNG opens again with the same camera.
- Docs: ADR 064 accepted; README (formats); ADR 006 (CLI flags); `desired-features.md` (export
  formats); `external-tools-plan.md`: steps 2 and 3 done.
- Size: about 250 lines.

### D4. An embedded preview in the DNG (optional, after B11; parked unless the user asks)

- The DNG gets an IFD0 preview (8-bit RGB, long edge 1024, developed with default settings) and
  the raw moves to a sub-IFD (`NewSubfileType` 0), the shape `preview-32x24.dng` already has. A
  large panorama then gets a thumbnail without a full decode (`RawImport.cpp:358`: a linear DNG is
  not halved).
- **Tests:** "The film strip takes the DNG's preview"; "LibRaw still finds the raw in the sub-IFD".
- Size: about 300 lines.

## Files touched

| Step | Files |
|---|---|
| L1 | `include/Develop.h`, `src/core/ProcessingPlan.{h,cpp}`, `src/core/PointwisePlan.h`, `src/core/TonePlan.h`, `src/core/ColorSettings.cpp` and a private header for `whiteBalanceDelta`, `src/core/Develop.cpp`, `src/core/Renderer.cpp`, `src/gpu/GpuPlan.{h,cpp}`, `src/gpu/shaders/develop.frag`; `tests/test_LinearRender.cpp` (new), GPU suite |
| D0 | `CMakeLists.txt`; `src/core/TiffSupport.{h,cpp}` (new); `tests/test_TiffSupport.cpp` (new), `tests/CMakeLists.txt` |
| L2 | `include/ImageExport.h`, `src/core/ImageExport.cpp`, `src/core/LinearTiff.{h,cpp}` (new); `tests/test_ImageExport.cpp` |
| L3 | `src/core/LinearTiff.{h,cpp}`; `tests/test_LinearTiff.cpp` (new) |
| L4 | `include/ExportSettings.h`, `src/core/ExportSettings.cpp`, `src/core/ExportPresetsJson.cpp`, `include/ExportBatch.h`, `src/core/ExportBatch.cpp`; fixture; tests |
| D1 | `include/ImageExport.h`, `src/core/ImageExport.cpp`, `src/core/ExportNaming.cpp`, `src/core/ExportSettings.cpp`, `src/core/LinearDng.{h,cpp}` (new); `tests/test_LinearDng.cpp` (new) |
| D2 | `tests/test_LinearDngRoundTrip.cpp` (new); `src/core/RawImport.cpp` (`use_camera_matrix`); fixes in `src/core/LinearDng.cpp` |
| D3 | `include/ExportSettings.h`, `src/core/ExportSettings.cpp`, `src/core/ExportPresetsJson.cpp`, `include/ExportBatch.h`, `src/core/ExportBatch.cpp`; fixture; tests |
| L5 | `src/cli/ExportCommand.cpp`, `src/cli/ExportPresetCommand.cpp`; `tests/test_Cli.cpp`, `tests/cli/ExpectExit.cmake` |
| L6 | `src/app/ui/ExportDialog.{h,cpp}`, `src/app/AppSettings.cpp`; `tests/test_ExportDialog.cpp` |
| L7 | `src/python/*`, `tests/python/test_linear.py`; `docs/adr/064-…`, `docs/adr/006-…`, `README.md`, `docs/desired-features.md`, `docs/ideas/external-tools-plan.md` |
| D4 | `src/core/LinearDng.cpp`; tests |

## Risks

- **A container built before 7a527a2 cannot build D0 and later**; D0's gate catches it. The steps
  before D0 (B1 to B3b, L1) do not need it.
- **libtiff's rational precision.** libtiff converts the float matrix to SRATIONALs itself; older
  versions were imprecise. D1's test reads the tags back and D2 checks the camera within 1e-4.
  If it falls short, the writer passes doubles (`TIFF_SETGET_DOUBLE` field info) or writes the tag
  with its own field definition.
- **exiv2 rewriting the DNG.** `embedMetadata` lets exiv2 rewrite the TIFF structure. D2 checks
  that the DNG tags and strips survive; the fallback is to write the EXIF IFD with libtiff
  (`TIFFCreateEXIFDirectory`) and skip exiv2 for DNG.
- **LibRaw's camera table.** For some makes LibRaw may apply its own black level or matrix even to
  a DNG. D2's real-camera case catches it; the fallback is a neutral `UniqueCameraModel` with
  Make/Model in EXIF only.
- **16-bit clipping.** A linear 16-bit TIFF and an ordinary DNG export clip what Exposure lifts
  above 1. Float TIFF does not; the hook's frames never lift (hook plan, B4).
- **Blown areas below a gain of 1.** A negative Exposure in a DNG export, and the hook's frames
  brighter than the darkest, read back neutral grey instead of white (section "The DNG"). The
  remedy is a float DNG or a carried clip mask, both out of scope.
- **Size.** Uncompressed 16-bit DNG is 6 bytes per pixel (144 MB at 24 MP, 600 MB for a 100 MP
  panorama). Lossless JPEG compression is future work.
- **Monochrome sensors** decode to one channel; the writer repeats it into three samples. No test
  sample exists.

## Review resolution (2026-12-20)

The review `docs/reviews/claude-opus-5-5_2026-12-20_linear-dng-plan.md` (17 findings) was decided
by the architect on the same day. Every finding is accepted, except where noted; the edits are in
this plan, the hook plan, `external-tools-plan.md`, ADR 063 and ADR 064, which stay proposed.

1. **Blown highlights (high).** Accepted, options (a) and (c): the linear render neutralises
   blown pixels toward their largest channel (L1, `ClipTarget::LargestChannel`, CPU and GPU), so no
   white-balance cast reaches a merge or a DNG, and blown stays white on reopening whenever the
   Exposure gain is 1 or more. Below 1 they read back neutral grey; documented in ADR 063 and 064.
   Blending toward white instead was rejected: at the hook's common level it would lift a bright
   frame's top stop up to 5 EV above the darker frames' data and make seams. D2's clip test is
   limited to Exposure 0, with a second test for −1.
2. **Blend colour space and nona's mode (medium).** Accepted: both built-in templates pass
   `--blend-colorspace=identity`; the Hugin template asks `nona` for HDR output (`-r hdr`) so it
   applies no response curve to float frames and keeps float. The option names are in the installed tools' help; B11
   verifies their effect on linear data, and the hook plan names the fallbacks.
3. **Hard mask (medium).** Accepted: the test becomes "flat regions equal the frames' common value
   within 1 %", and the proposal and hook plan say linearity of 16-bit frames comes from
   identity blending (float frames are only approximately linear: ADR 063 section 4).
4. **A destination that moves a sidecar (medium).** Accepted and widened beyond the review's (a):
   `PreflightState::MovesSidecar` follows from `sidecarPath`'s rule (an image of that stem
   that is not a RAW, or a RAW when the destination is a RAW) and applies to every export format,
   which closes the same gap in today's TIFF/PNG/JPEG exports. A JPEG beside its RAW keeps its
   plain name. The rule as worded is wider than needed in one case; see the note under D3.
   D3, ADR 064 §6.
5. **Multiplier normalisation (medium).** Accepted: D1 stores `v × min(A′)/A′`; D1 and D2 test a
   red multiplier below green; ADR 064 notes the source decode's harmless offset.
6. **B7a too large (medium).** Accepted: result placement is the new step B7c (hook plan), run
   before B7a.
7. **Result EXIF (low–medium).** Accepted, first option: the result's EXIF carries the darkest
   frame's ExposureTime, FNumber and ISO (the exposure its pixels have), through B4b's capture
   overrides; `BaselineExposure` and the sidecar's Exposure stay `E_ref + h`. A result used as a
   frame of another merge is then matched correctly. B7b tests it.
8. **Quantisation (low).** Accepted: ADR 063's consequences say it; the 5 EV limit stays; float DNG
   is named as the later remedy.
9. **Repeated frames (low).** Accepted: B7a refuses duplicate frame paths (`invalid_argument`), B8
   reports a usage error.
10. **libtiff open functions (low).** Accepted: `TIFFOpenExt`, `TIFFOpenWExt`,
    `TIFFClientOpenExt` (D0).
11. **`use_camera_matrix` (low).** Accepted, both options: D2 sets it before `open_file` (its
    default value, so no behaviour change) and tests the dependency.
12. **"The same picture" (low).** Accepted: reworded in the decisions and ADR 064. The optional
    sidecar for a DNG export is rejected: exports write no sidecars (ADR 062).
13. **L1's first test (low).** Accepted: noise reduction off, on a fixture with no pixel in the
    clip band.
14. **D1 checks against LibRaw itself (low).** Accepted: one real case through `rawimport` in D1.
15. **Free-space formula (low).** Accepted: hook plan, "The design in one page", step 2.
16. **Alpha in the tools' TIFFs (low).** Accepted: associated alpha divided out, unassociated
    taken as is (L3, ADR 064 §5).
17. **Nits.** Accepted: ADR 063 §2's EV wording; the proposal's "Tests" row annotated; ADR 063 §1
    and B7a say that ignore settings and original never take the open shot's document.

The container gate for D0 (`pkg-config --exists libtiff-4`, version 4.5 or newer) is part of D0.

## Open questions

Shared with the hook plan, which lists all of them with its own. Answered by the architect on
2026-12-20 (the user may still overrule them):
- *Exposure in an ordinary DNG export* (was 4): baked in, `BaselineExposure` 0 (Decisions).
- *D4* (was 7): parked unless the user asks; it stays at the end of the step list as optional.

Also answered:

5. *libtiff headers in the image:* done in 7a527a2; the headers are present in the container
   (4.7.0). D0's gate remains as a check.
