# Linear exports stay in camera space and a linear DNG reads back as a raw

Status: accepted by the user, 2026-12-23 (marked accepted 2026-12-21, proposed 2026-12-20), branch `external-tools`. The plan is
[linear-dng-plan.md](../ideas/linear-dng-plan.md) (L1 to L7, D0 to D3, optional D4), steps 2 and 3
of [external-tools-plan.md](../ideas/external-tools-plan.md). The external-tool hook
([ADR 063](063-external-tools-run-on-exported-frames-and-their-result-is-imported.md)) hands its
linear frames over and takes its result back through it. The user decided on 2026-12-19 that
linear TIFF and linear DNG are ordinary export formats and that the DNG is written with libtiff,
and on 2026-12-20 that both come before the hook's frame recipe. The review of 2026-12-20
(`docs/reviews/claude-opus-5-5_2026-12-20_linear-dng-plan.md`) is resolved in the plan's "Review
resolution".

Every export today is developed (ADR 007, ADR 060) and converted to an output space
(`exportImage`, ADR 057), through `QImageWriter`, at 8 or 16 bits. Tools that merge frames want
the opposite: linear values, no tone or look, ideally before the camera matrix, so that the merge
can be developed afterwards like one raw.

## Decision

| Question | Decision |
|---|---|
| What linear means | Camera RGB, linear, demosaiced, upright: the same contract a decoded RAW has (camera values times the white-balance multipliers the encoding names), so a linear buffer can be developed again or written as a raw without any other description (section 1). |
| What a linear render applies | The shot's noise reduction, lens corrections, spots, white balance (as camera-channel gains), Exposure (as a gain), orientation, rotation and crop, and the requested size, and the clip signal (ADR 061) neutralising blown pixels toward their largest channel. Nothing else after Exposure in the chain: no camera matrix, base look, tone, Presence, curves, shoulder, colour, masks or effects, and no output sharpening. |
| Where it lives | A field of the render request, `RenderRequest::rendering` (`Developed`, `LinearCamera`), resolved in `planFor`, so both backends run it as a plan and the plan's digest follows it (section 2). |
| Linear TIFF | RGB, 16-bit integer or 32-bit float, uncompressed, no ICC profile, EXIF `ColorSpace` uncalibrated, capture metadata as ADR 032 selects. Exposure baked in. |
| Linear DNG | One IFD, LinearRaw, 16-bit integer, uncompressed, three samples; camera values before white balance with `AsShotNeutral`; one `ColorMatrix1` at D65 derived from what arraw keeps of the camera; `BaselineExposure` as the caller says (0 for an ordinary export, where Exposure is baked in); EXIF through exiv2 (section 3). |
| Reading back | arraw opens the DNG through LibRaw like any raw and gets the source's camera description back (section 4). |
| Tools' TIFFs | Read through libtiff as numbers, with no colour conversion, in an encoding the caller gives (section 5). |
| libtiff | Linked PRIVATE to core, 4.5 or newer, opened only through the `…Ext` functions (`TIFFOpenExt`, `TIFFOpenWExt`, `TIFFClientOpenExt`) with per-handle error handlers; no libtiff type in `include/`. |
| Non-RAW sources | A linear export of a JPEG, PNG or TIFF fails that file (`ExportProblem::NeedsRaw`). |
| Naming | A destination, of any format, that would change the sidecar name of an image of the same stem in its folder is in the way (`PreflightState::MovesSidecar`), numbered or failed by the batch's naming rule (section 6). |
| Settings | `ExportSettings::linear`, `floatSamples`, `ImageFileFormat::Dng`; in the presets file `"encoding": "camera-linear"`, `"bitDepth": 32`, `"format": "dng"`, new values of existing keys, so an older arraw lists such a preset as unusable instead of exporting it wrongly, and the version stays 1 (ADR 054). |

### 1. The linear buffer

An `ImageBuffer` in `CameraNative` encoding whose `toWorking`, `daylightScale` and
`asShotMultipliers` are the source's and whose `appliedMultipliers` are the white balance now in
the pixels: the decode's multipliers times the delta the settings ask for (`colorMatrixFor`,
ADR 008). Exposure is a scalar and has no place in an encoding; it is in the pixels.

### 2. The linear plan

`planFor` with `LinearCamera` keeps the Denoise, Lens, Spots, Geometry and Resize blocks, sets the
pointwise block to `Exposure gain × diag(white-balance delta)` with every other control off, and
empties the effects block. `develop` and `Renderer` tag the result with the linear encoding.
`developUntil` and `resumeFrom` refuse a linear request until a front end needs one.

Blown pixels. The decode clips each white-balanced channel at 1, so a blown pixel is neutral under
the as-shot white balance; the delta `D` would give it a cast (`D_r, 1, D_b`). The linear plan
keeps the ADR 061 clip signal `s` from the source but changes its target: in the blend's place the
colour moves toward its largest channel, `c + s·(max(c) − c)` (`ClipTarget::LargestChannel`),
instead of toward white. That is scale-invariant, so the Exposure gain does not change where it
acts, and it keeps the pixel's level, which matters when frames are merged at a common level.
Pixels more than 1 EV below the clip are untouched. The device changes by one field of the
pointwise block and one branch in `develop.frag`, mirrored by `developPixel` (ADR 011); a
developed render keeps the `White` target and is unchanged.

### 3. The DNG

LibRaw derives `rgb_cam` and `pre_mul` from a DNG's `ColorMatrix1` (`cam_xyz`) by multiplying it
with its sRGB-to-XYZ constant, normalising the rows to sum 1 and inverting. arraw keeps exactly
those two (ADR 007: `toWorking` holds `rgb_cam`, `daylightScale` holds `pre_mul`). So the writer
inverts the derivation:

```
R = workingToSrgb × toWorking          (LibRaw's rgb_cam)
ColorMatrix1 = diag(1 / daylightScale) × R⁻¹ × xyz_rgb⁻¹
```

with LibRaw's own `xyz_rgb`, and LibRaw reads back the same `rgb_cam` and `pre_mul`. One matrix,
`CalibrationIlluminant1` D65, as the camera tables LibRaw uses are D65; no `ColorMatrix2`, no
`ForwardMatrix`.

Pixels are stored before white balance, as DNG wants: `v × min(A′) / A′` with `A′` the
`appliedMultipliers`, and `AsShotNeutral = 1/A′` (green 1). LibRaw applies the as-shot
multipliers divided by their smallest, arraw normalises them by green, and the factor `min(A′)`
reconciles the two, so the re-decode gives back exactly `v` and nothing is clamped (it is 1 when
green is the smallest multiplier, the usual case). The source decode has the same scalar mismatch
today, harmless because it is a constant exposure offset per file.

Clipped highlights. A blown pixel, neutralised to `max(D)·g` (section 2, `g` the Exposure gain),
reads back at LibRaw's clip in every channel whenever `g ≥ 1`, so blown stays white and the clip
signal finds it: As Shot, any custom white balance, Exposure 0 or more. With `g < 1` (a negative
Exposure baked into an ordinary export; the hook's frames brighter than the darkest, ADR 063) it
reads back neutral at `g·max(D)`; once `g ≤ 1/2` that is below the clip band, so the clip signal
does not find it and the develop renders it light grey without a cast rather than white. A
16-bit DNG has no value above white to say "this was clipped"; a float DNG or a carried clip mask
would, and both are out of scope.

`WhiteLevel` 65535, `BlackLevel` 0, `DNGVersion` 1.4.0.0,
`DNGBackwardVersion` 1.1.0.0, `UniqueCameraModel` from Make and Model. libtiff writes the IFD into
memory; `embedMetadata` adds the EXIF as for every export; `QSaveFile` commits the file.

### 4. Reading back

arraw opens the DNG through the existing raw path: LibRaw reads uncompressed LinearRaw DNGs, as
the committed fixtures prove. LibRaw uses the embedded matrix rather than its camera table only
while `use_camera_matrix` is non-zero at `open_file`; it is LibRaw's default, and arraw sets it
explicitly before opening (ADR 005: every parameter set). The round trip is the contract: the
`CameraNative` read back
equals the source's within 1e-4, and developing the DNG with default settings equals developing
the linear render it came from with default settings. arraw keeps ignoring `BaselineExposure` when
it opens a DNG: honouring it would change how every Adobe-converted DNG already looks, and the base
look (ADR 060) plays that role. A DNG that needs an exposure in arraw carries it in its sidecar, as
the hook's result does (ADR 063).

### 5. A tool's TIFF

`readLinearTiff(path, encoding)` reads 8 or 16-bit unsigned or 32-bit float samples, three or four
(the fourth is alpha, returned straight: associated alpha is divided out, unassociated or
unspecified alpha taken as it is), contiguous or planar, strips or tiles, with any compression the
linked libtiff decodes, ignores any ICC profile, and refuses palette, CMYK, YCbCr, bilevel and signed
layouts with the reason. What the numbers mean is the caller's: the hook passes the reference
frame's linear encoding.

### 6. A destination that moves a sidecar

`sidecarPath` gives an image `<stem>.xmp` unless another image shares its stem, and then
`<name>.<ext>.xmp`; a RAW keeps `<stem>.xmp` unless another RAW shares it (`Sidecar.h`,
`sidecarPath`). A new file therefore moves the sidecar name of an image of the same stem when that
image is not a RAW, or when both are RAWs: the image loses its settings, and a new RAW (a DNG)
adopts the old `<stem>.xmp`, settings and all. `IMG_1234.dng` beside `IMG_1234.CR3` or beside
`IMG_1234.JPG`, and a TIFF export `IMG_1234.tif` beside `IMG_1234.jpg`, are such cases; a JPEG
written beside its RAW is not (a RAW gives way only to another RAW). Preflight treats such a
destination as in the way **for every format** (this closes the same gap in the existing TIFF, PNG
and JPEG exports); under `DuplicateNames::Number` an item without a destination becomes
`IMG_1234_2.<ext>`; an item with an explicit destination keeps its name and fails with
`DestinationMovesSidecar`. The app's single-photo export suggests a name that passes
(`suggestedExportPath`) and warns about a typed name that does not (`sidecarMovedBy`); the
export dialog's "DNG beside its RAW" (L6) uses the same helper.
The rule has known limits (an orphan `<stem>.xmp`, and files of one batch with explicit
destinations); see "Known limits" under D3 in `docs/ideas/linear-dng-plan.md`.

**Decision (2026-12-21): the wide rule is kept.** Any same-stem image blocks the name, whether or
not it has a sidecar, even though `sidecarPath` would not move the sidecar of an image already
named `<name>.<ext>.xmp`. Reasons: the rule is simple and cannot lose edits, and it needs no
look at the sidecar files. Consequences: in the CLI, exporting the same shots as JPEG and as TIFF
or PNG into one folder fails per file; in the app, a batch gets `_2` names; an older `IMG.tif`
beside a RAW makes the export `IMG_2.jpg`.

## Alternatives considered

- **Linear Rec.2020 (the working space) instead of camera space.** One ICC-taggable file any
  colour-managed tool understands, and no matrix to carry. Rejected for the DNG path: LinearRaw is
  camera space, white balance is only a white balance in camera space (ADR 007), and a merge
  developed afterwards needs both. Still possible later as a third linear option.
- **Float DNG.** Headroom above white in principle. Rejected for now: arraw decodes raws to 16-bit
  integers and clips at white (ADR 005), and LibRaw rescales float DNGs by their content
  (`convertFloatToInt`), which ADR 005 forbids; the headroom would not reach the develop.
- **The Adobe DNG SDK.** Complete and authoritative. Rejected as too heavy a dependency for a
  dozen tags (it brings XMP and JPEG code of its own, and its build is a burden on three
  platforms).
- **A hand-written TIFF writer**, as `tests/fixtures/make_raw_fixtures.py` is in Python. No new
  dependency. Rejected: the user chose libtiff, and reading the tools' results needs LZW, deflate,
  tiles, planar layouts and float, which a small writer does not give.
- **Writing float TIFF through `QImageWriter`.** No new dependency for the writer. Rejected: no
  control over sample format, alpha and profile, and no reader for the tools' layouts.
- **EXR, or a float TIFF with a sidecar describing the camera.** Readable only by arraw for the
  result, and nothing a raw editor opens.
- **Two matrices (`ColorMatrix1` and `2`) from LibRaw's tables.** More faithful to other DNG
  readers' temperature interpolation, but arraw holds one matrix per camera and LibRaw would read
  back something arraw did not use. One matrix keeps the round trip exact.
- **`BaselineExposure` instead of baking Exposure into an ordinary DNG export.** Lossless and
  honoured by Adobe, and it would keep blown areas white, but arraw and other LibRaw readers
  ignore it, so the file would open at another brightness in arraw. Rejected by the architect
  (2026-12-20); the user may reopen it.
- **Blending blown pixels toward white in a linear render** (ADR 061's own target). Blown areas
  would read back white at any Exposure, but a linear buffer's top stop would be stretched toward
  white, up to 5 EV at the hook's common level, which breaks merges. Neutralising keeps the level.
- **Normalising the stored values by green, as arraw does elsewhere.** Simpler, but a channel
  whose multiplier is below green would exceed white and be clamped, and the re-decode would be
  brighter by `1/min`.

## Consequences

- Core links libtiff. The dev container, CI (`tools/ci/install-deps.sh`: `libtiff-dev`), Fedora
  (`libtiff-devel`) and Windows (`vcpkg install tiff`, already built for Qt's TIFF plugin) have its
  headers in their dependency lists. macOS needs them too (Homebrew `libtiff`), but has no
  dependency list yet.
- Two new export kinds, available in the CLI, the app and Python: linear TIFF (16 or 32 bits) and
  linear DNG (16 bits).
- A linear 16-bit TIFF and an ordinary DNG clip what a positive Exposure lifts above white; float
  TIFF does not. The hook never lifts a frame (ADR 063).
- A negative Exposure baked into a DNG leaves blown areas light grey, not white, when the DNG is
  reopened (section 3).
- A DNG export is not "the same picture" reopened: the base look, tone, colour and masks are not in
  it, reopening applies the RAW default colour noise reduction a second time (exports write no
  sidecar, ADR 062), and its lens EXIF invites a second lens correction if the user turns it on.
- Exports, of every format, no longer detach a same-stem image's sidecar (section 6); such a
  destination is numbered.
- A blown pixel in a linear TIFF is neutral (its largest channel), not the camera's clipped
  values under the new white balance.
- A linear TIFF opened in arraw or any viewer looks dark and green: it carries no colour
  description. The DNG is the format to open again.
- DNGs are uncompressed: 6 bytes per pixel. A 100 MP panorama is 600 MB, and without an embedded
  preview its thumbnail needs a full decode (D4 adds one).
- `exportImage` now has two writers, chosen by the image's encoding: QImage for developed images,
  libtiff for camera-native ones.
