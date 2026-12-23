# The external-tool hook (external tools steps 1 and 4) — plan

Status: implemented (B0 to B11; B11b not needed), accepted by the user 2026-12-23; proposed 2026-12-19, branch `external-tools`; **revised 2026-12-20** after the user's
decisions of that day (frame modes, the linear round trip first, capture-exposure matching, a
linear DNG result) and the B0 review of ADR 063
(`docs/reviews/claude-opus-5-5_2026-12-19_external-tools-hook-implementation.md`, "Review
resolution" below), and again after the second review of the same day
(`docs/reviews/claude-opus-5-5_2026-12-20_linear-dng-plan.md`, resolved in linear-dng-plan.md,
"Review resolution"). This is the detailed plan of steps 1 and 4 of
[external-tools-plan.md](external-tools-plan.md). It is built on the shared export layer of
[export-batch-plan.md](export-batch-plan.md) (A1 to A14, done, ADR 062) and on the linear export
and DNG writer of [linear-dng-plan.md](linear-dng-plan.md) (L1 to L7, D0 to D3), which come
before B4. The decision record is ADR 063 (revised draft), beside ADR 064 for the linear formats.

Out of scope: Python, focus peaking, a float DNG result, and the "Edit in…" round trip with a
watched file. A custom tool in the "apply settings" mode covers the blocking half of "Edit in…"
(run, wait, import); watching a file an editor keeps open is parked.

## Decisions

The user's rows are dated. The rest are *(proposed)* and are open to the user's overruling (see the answered questions at the end).

| Question | Answer |
|---|---|
| Hook | User, 2026-12-19. Hand the frames to the tool, run it as a subprocess, import the result. Library first, then the CLI and the app. |
| Order | User, 2026-12-20. The linear round trip (linear-dng-plan.md) comes before the frame recipe (B4). "Hook first with 16-bit TIFF" is withdrawn. |
| Frame modes | User, 2026-12-20. Every run hands the tool its frames in one of four modes: **original**, **ignore settings**, **apply settings**, **linear** (section "Frame modes"). Each tool declares its default mode and the modes it accepts; a run may pick another accepted one (run dialog, `--mode`). |
| Built-in presets | User. Hugin panorama and `align_image_stack` + `enfuse` focus stack, defined in code. 2026-12-20: default and only mode **linear**; they return a linear DNG. |
| Result | User. Beside the first source, imported. 2026-12-20: its format follows the mode. Linear frames give a **linear DNG** (LinearRaw, colour matrix, as-shot neutral and EXIF of the reference), which arraw opens like a raw, so the base look applies to the result when it is developed. The other modes give whatever the tool writes (usually TIFF), imported as it is. |
| Exposure matching | User, 2026-12-20. In linear mode each frame is corrected by its capture EV difference (shutter, aperture, ISO) from the reference, a plain gain on linear data, on top of the reference's Exposure. A frame without that metadata fails preflight with a clear message. *(architect, was open question 1)* The gains are taken relative to the darkest frame so no frame is lifted above white, and the difference is given back to the result; it develops exactly as bright as matching at the reference would (section "Linear frames"). *(architect, was open question 2)* A field that **no** frame records (an adapted manual lens writes no FNumber) cannot differ between frames as far as arraw can know, so it is left out of every frame's brightness, with a warning naming it; a field missing from **some** frames fails preflight. |
| White balance | User, 2026-12-19. The reference's for every frame (linear mode). |
| Per-frame settings | User. Only lens corrections and noise reduction (and the demosaic) besides white balance and exposure (linear mode). |
| Reference | User. The current shot (the open one when it is selected), else the first. |
| Templates | User. An argument vector with no shell. *(proposed)* Placeholders `{inputs}`, `{first}`, `{output}` (names relative to the working folder), `{workdir}` (absolute), `{files:PATTERN}`, and `{{`/`}}` for literal braces (section "Templates"). |
| Storage | User. `external-tools.json` in `configDirectory()`, versioned as in ADR 051/054: custom tools, optional `searchPaths` per platform, optional `workRoot`. Relative `searchPaths` and `workRoot` are taken from the configuration directory; `~` and environment variables are not expanded. |
| Working folder | User, 2026-12-19. In the system temporary location (or `workRoot`), with a free-space check. *(proposed)* Deleted on success and on cancel unless `keepWorkdir`; kept on failure. |
| Provenance | User, 2026-12-19. `xmpMM:Ingredients` plus `arraw:derivedBy` in the result's sidecar. |
| Sidecars | User. An unreadable sidecar fails the file, as in every export (ADR 062). The sources and their companions are protected: nothing is written over them. |
| Process | *(proposed)* `QProcess` in core, behind a private header. Programs resolved with `QStandardPaths::findExecutable` over the tool's search paths, then `PATH`. stdout and stderr to `<workdir>/tool.log`. Cancel terminates, then kills after 2 s. No timeout. |
| Fake tool | *(proposed)* A compiled helper, `arraw-fake-tool` (tests only), so the unit tests run on Windows too. |
| CLI | User, 2026-12-19. `arraw-cli tool list | show NAME | run NAME FILES… [--mode MODE] [--reference FILE] [--keep-workdir] [device options]`. `run` prints the result's path on stdout. |
| App | *(proposed)* **Merge ▸** in the film strip's context menu and the File menu; a run dialog when the tool accepts more than one mode. User, 2026-12-19: custom tools are edited in a dialog (B10b); *Edit Tools File…* stays as a secondary action. |
| Real tools in tests | User. Real-tool cases skip when the programs are missing; Linux CI installs `hugin-tools`, `enblend` and `enfuse` (done, `tools/ci/install-deps.sh`). *(proposed)* CI sets `ARRAW_REQUIRE_MERGE_TOOLS=1`, so they fail there instead of skipping. |

## Frame modes

| Mode (token) | What the tool gets | Settings | Result |
|---|---|---|---|
| **original** (`original`) | Each shot's primary file, copied unchanged into the working folder as `frame-NNN.<ext>` (extension kept). No render. | None. The open shot's document is never used. | What the tool writes, imported as it is. |
| **ignore settings** (`ignore-settings`) | 16-bit Adobe RGB TIFF, capture metadata. | The shot's default state: the sidecar is not read (`useSidecars = false`). For a RAW that is `defaultStateFor` (the default base look, the default colour noise reduction) with the default negative (AHD, no lens correction); for a JPEG, PNG or TIFF it is the identity. Orientation applies, as always. The open shot's document is never used, so its unsaved edits do not leak in. | As original. |
| **apply settings** (`apply-settings`) | 16-bit Adobe RGB TIFF, capture metadata. | All of each shot's own develop settings, as arraw shows it: the active state (the current recipe, which may be based on a snapshot; no snapshot is switched to). In the app the open shot goes as it is now, unsaved edits included, as the single-photo export does; every other shot as saved. In the CLI, as saved. | As original. |
| **linear** (`linear`) | Linear camera-space TIFF (float by default, 16-bit if the tool asks), section "Linear frames". | Lens corrections, noise reduction and demosaic of each shot (read as in apply settings); white balance and exposure matched; nothing else (no crop, rotation, spots, masks, tone or colour). | A linear DNG, section "The linear result". |

Every rendered mode uses an `ExportSpec` with `snapshot` none, `filter` all (a rejected frame is
still a frame), the capture group of metadata only (no location, no descriptive), and an explicit
destination in the working folder with `CollisionPolicy::Refuse`. Exports never write sidecars,
so none appear in the working folder.

## Linear frames

Preflight (B4), each failure naming the frames and the reason, nothing written:
- every frame is a RAW (`CameraNative`); else "linear needs RAW frames: X is not one; choose
  apply settings";
- every frame has the same camera colour (`toWorking` and `daylightScale` equal within 1e-4), since
  one DNG holds one matrix; else "frames come from different cameras";
- every frame records ExposureTime, FNumber and ISO (`ExifInfo`), each positive; else "X lacks the
  f-number". A field that no frame records is left out of the brightness of every frame, with the
  warning "no frame records the f-number: assumed equal" (manual lenses);
- the frames' capture brightness spans at most 5 EV (the Exposure range, `ToneSettings.h:11`);
- for a focus stack, every frame has the same size after orientation (`align_image_stack` needs it).

Exposure. A frame's capture brightness in stops is `B = log2(t × S / N²)` (shutter `t` in seconds,
ISO `S`, f-number `N`). With `B_ref` the reference's and `B_min` the darkest frame's:
- frame `i` gets Exposure `B_min − B_i` EV (≤ 0, a gain of at most 1), so every frame is at the
  darkest frame's capture and no recorded highlight is lifted above white;
- the headroom `h = B_ref − B_min` (≥ 0) and the reference's own Exposure `E_ref` are given back to
  the result: its sidecar's Exposure is `E_ref + h` (clamped to the range, with a warning) and its
  DNG's `BaselineExposure` is `E_ref + h`, for editors that honour the tag.

When every frame shares one exposure, `h = 0` and this is exactly "the reference's Exposure on
every frame". Relative to the reference each frame is corrected by `B_ref − B_i`, as the user
decided; only where the common level sits differs, and the result develops the same.

Blown areas. The linear render neutralises blown pixels (linear-dng-plan.md, "Blown pixels"), so
an auto-white-balanced series brings no cast into the merge. A blown area from a frame brighter
than the darkest sits below white at the common level and develops light grey, not white,
wherever no darker frame covers it (ADR 063, consequences).

White balance. Every frame takes the reference's: Custom at the reference's temperature and tint,
an As Shot reference giving the light its decode applied, its applied multipliers through
`temperatureForGains` (as rendering resolves As Shot, so the reference's own `whiteBalanceDelta`
stays unity), and a Custom half left unnamed likewise. With one camera this is one set of
camera-channel gains for all frames; the linear render applies it relative to each frame's
applied multipliers (linear-dng-plan.md, "What a linear buffer is").

Per frame (`toolFrame`): `resetState` of the frame, then its own noise reduction, lens and
demosaic (`withCopiedSettings` over `copiedSettingsOf(frame)`), then the white balance above
(Custom at the reference's applied multipliers through `temperatureForGains` when it is As Shot)
and the Exposure; rendered with `RenderRequest::rendering = LinearCamera` (L1) and written as a
linear TIFF (L2) with the tool's depth.

Metadata. The capture group, with two overrides (B4b): `FocalLengthIn35mmFilm` from the lens facts
when the source has none, and the exposure triple (ExposureTime, FNumber, ISO) of the darkest
frame, since that is the exposure every frame now has. Otherwise `pto_gen` would read each
frame's own exposure into `Eev`, and `nona` would correct the frames a second time.

## The linear result

The tool writes `{output}` as `result.tif` (16-bit or float, RGB or RGBA). The run reads it with
`readLinearTiff` (L3) in the reference frame's linear encoding (the common white balance as its
`appliedMultipliers`), and writes `<stem><suffix>.dng` with the DNG writer (D1), the reference as
the EXIF source with the darkest frame's ExposureTime, FNumber and ISO as capture overrides (B4b:
the exposure its pixels have, so a result used as a frame of another merge is matched correctly),
and `baselineExposure = E_ref + h`. Transparent borders become black. The 16-bit result holds
regions from the brightest frames `h` stops down, so they keep `16 − h` bits (11 at the 5 EV
limit), about a 12-bit raw pushed 5 stops; a float DNG is the later remedy. The
result's sidecar is written fresh (B6): the provenance, and an initial develop state that is the
result's default state with
- Exposure `E_ref + h`,
- the reference's base look,
- noise reduction off (the frames had theirs),
- white balance As Shot, which is the reference's through the DNG's `AsShotNeutral`.

Lens corrections are off by default (ADR 050) and stay off. *(architect, was open question 3)*
Nothing more of the reference is carried: the merged raw starts fresh, as in Lightroom's model,
and the user can paste the reference's settings onto it (ADR 059).

## Templates

A tool is a name, a kind (`Panorama`, `FocusStack`, `Custom`), a result suffix, a result
extension (the non-linear modes; default `tif`), a default mode, the accepted modes, a linear
depth (16 or 32, default 32), and a list of steps. A step is an argument vector. Placeholders:
- `{inputs}`: every frame, one argument each, in order: names relative to the working folder
  (`frame-001.tif`), which is the step's current directory;
- `{first}`: the first frame, relative;
- `{output}`: the tool's result, relative: `result.tif` in linear mode, else
  `result.<result extension>`;
- `{workdir}`: the working folder, absolute;
- `{files:PATTERN}`: when the step starts, the files of the working folder that match a `*`
  pattern, sorted, relative; no match fails the step, naming the pattern;
- `{{` and `}}`: a literal `{` and `}`.

Grammar: a list placeholder (`{inputs}`, `{files:…}`) must be a whole argument; a scalar one may
sit inside an argument. An unknown placeholder, a lone `{` or `}`, a step without a program, a
tool with no `{output}`, an unsafe suffix or extension, an unknown mode, a default mode outside
the accepted ones, and no accepted mode make a tool invalid; an invalid tool in the file is
unusable and kept verbatim. Arguments are UTF-8 `std::string`s; paths enter through `u8string()`
and reach `QProcess` through `QString::fromUtf8`.

Suffix: the stored suffix wins. The custom-tool dialog proposes `-<slug of the name>` for a new
tool. Built-ins: `-pano`, `-stack`.

Frames: built-in kinds need two or more; a custom tool one or more.

Windows: a step whose program is `cmd.exe`, or a `.bat` or `.cmd` file (which `CreateProcess`
would start through `cmd` anyway), is run as `cmd /d /s /c PROGRAM ARGS…`, and **every expanded
argument is checked first**: one holding `%`, `^`, `&`, `|`, `<`, `>`, `"`, `!`, a carriage return
or a newline fails the step before it starts, naming the argument. Relative frame names keep the
generated arguments clear of these.

## What the code does today (verified)

- No `QProcess` in `src/`. Core links Qt Core (`CMakeLists.txt:423`).
- Export presets: `include/ExportPresets.h`, `src/core/ExportPresetsJson.{h,cpp}`,
  `src/core/ExportPresetStore.cpp` (lock, re-read, apply, `QSaveFile`; refuses newer or unreadable
  files); fixtures `tests/fixtures/config/export-presets/v1/`; CLI `src/cli/ExportPresetCommand.*`.
- `configDirectory()` (`ConfigDirectory.h:23`); `ARRAW_CONFIG_DIR` per process in the suites.
- Partial edits: `copiedSettingsOf` / `withCopiedSettings` (`include/Edits.h`) carry
  `NoiseReduction`, `Lens`, `Demosaic`, `WhiteBalance` and `Exposure` by section, RAW-only rule
  (ADR 008); As Shot copies as As Shot; `defaultStateFor` (`DevelopState.cpp:13`) gives a RAW the
  default base look and colour noise reduction; `asShotTemperature` (`WhiteBalance.h:89`).
- `ExifInfo` has `exposureTime`, `fNumber`, `photographicSensitivity`, `focalLength`,
  `focalLengthIn35mmFilm` (`include/ExifInfo.h`).
- The batch: `ExportItem` (input, document, pixels, destination, companions), `ExportSpec`
  (request, options, metadata, useSidecars, snapshot, filter, edit, naming, collisions),
  `runExportBatch` and `exportPhoto` (`include/ExportBatch.h`). The edit is one function for the
  batch, so per-frame values are looked up by the photograph's path.
- `uniquePath` checks the file only (`ExportNaming.h:91`).
- Sidecars: no provenance field (`Sidecar.h:95`); `sidecarPath` names `IMG_1234-pano.xmp` for a
  lone file, and `<name>.<ext>.xmp` when two images share a stem (`:192`); `writeSidecar(photo)`
  writes a develop state.
- Film strip: `FilmStrip::setActive`, `refreshFolder()`, `setExportPresetMenuFiller` (the pattern
  for **Merge ▸**).
- `tools/ci/install-deps.sh` installs `hugin-tools`, `enblend` and `enfuse` (since 2026-12-20).
  They are installed in the dev container too.

## The design in one page

```
include/ExternalTools.h     FrameMode (+ tokens), ExternalToolKind, ToolStep, ExternalTool {name,
                            kind, steps, resultSuffix, resultExtension, defaultMode, modes,
                            linearDepth, builtIn}, builtInExternalTools(), Placeholders,
                            expandStep(), validateTool(), findPrograms(), cmdArgumentProblem()
src/core/ExternalToolsJson  external-tools.json (private)
include/ExternalTools.h     ExternalToolCatalog, ExternalToolStore
src/core/ConfigFileLock     extracted from ExportPresetStore (private)
include/ExternalToolRun.h   CaptureExposure, captureExposureOf(ExifInfo), FrameProblem,
                            FramePlan, planFrames(mode, kind, frames, reference), toolFrame,
                            frameSpecOf(mode, tool); ExternalToolJob, ToolProgress,
                            ExternalToolResult, runExternalTool
include/ImageExport.h       CaptureOverrides in ExportMetadata; ExportItem::captureOverrides
src/core/ToolProcess        runToolStep (private)
src/core/ResultPlacement    placeResult: free stem, no-replace move, hidden cross-FS copy (private)
include/Sidecar.h           Provenance, SidecarContents::provenance, writeResultSidecar()
src/cli/ToolCommand         tool list | show | run
src/app/ExternalToolQueue   worker thread, one run at a time
src/app/ui                  Merge ▸, run dialog, custom-tool dialog, progress, Show Log
```

A run:
1. Validate the job (a repeated frame path is refused); open each frame as its mode needs
   (sidecar or not; the open shot's document only in apply settings and linear); preflight (B4).
   A failure stops here, and nothing is written.
2. Make the working folder; check its free space and the destination's (best effort). The frames'
   bytes are estimated before they exist: in the rendered modes the sum over frames of width ×
   height after orientation × bytes per pixel (6 for 16-bit RGB, rendered or linear; 12 for float
   linear; plus 2 or 4 when the source has transparency); in original mode the source files'
   sizes. The working folder needs that times 4 for a panorama, 3 for a focus stack, 2 for a
   custom tool. The destination needs the expected result: 6 bytes per pixel of the sum of the
   frames' pixels for a panorama, of the largest frame otherwise.
3. Hand over the frames: copy them (original), or export them through `runExportBatch` with a
   `Renderer` made for this phase only and destroyed after it.
4. Run each step with expanded arguments.
5. Check that `{output}` exists.
6. Linear: read it and write the DNG into the working folder. Others: take it as it is.
7. Move it to a free name beside the first source (section "Placing the result").
8. Write the result's sidecar: provenance, and the initial state in linear mode.
9. Delete the working folder, unless the run failed or `keepWorkdir` is set.

Progress has three phases: handing over (per frame), running (per step), importing.

### Placing the result

- A name is free when the folder holds **no entry whose stem equals it, case-insensitively**, with
  any extension (a sidecar included). This keeps a stale `IMG_1234-pano.xmp` from attaching to a
  new result, and keeps an old `IMG_1234-pano.tif` from becoming the companion of a new
  `IMG_1234-pano.dng`. The first free of `<stem><suffix>`, `<stem><suffix>_2`, … is taken.
- The move never replaces. On another file system the result is first copied to a hidden name in
  the destination folder (`.arraw-result-<random>`, not listed by the film strip). Then comes a
  no-replace rename: `MoveFileExW` without `MOVEFILE_REPLACE_EXISTING` on Windows; `link` then
  `unlink` on POSIX, and where links are not supported (FAT, some network file systems) an
  exclusively created placeholder (`O_CREAT | O_EXCL`) that the rename then replaces. A name taken
  meanwhile gives the next free number. A seam forces the copy path in tests.
- `writeResultSidecar` refuses to write over a sidecar that appeared meanwhile; the result then
  stays without one, with a warning.

### Built-in templates

Tuned against the real tools in B11. Names are relative to the working folder.
- **Hugin panorama** (`hugin-panorama`, suffix `-pano`, linear, float frames):
  1. `pto_gen -o project.pto {inputs}`
  2. `cpfind --multirow -o project.pto project.pto`
  3. `cpclean -o project.pto project.pto`
  4. `autooptimiser -p -l -s -o project.pto project.pto` (positions, level, size; no lens or
     photometric optimisation: Arraw corrected the lens and matched exposure and white balance)
  5. `pano_modify --canvas=AUTO --crop=AUTO -o project.pto project.pto`
  6. `nona -r hdr -m TIFF_m -o remapped project.pto` (HDR output: float layers, and no response
     curve for float frames, which `pto_gen` marks as linear)
  7. `enblend --blend-colorspace=identity -o {output} {files:remapped*.tif}`
- **Focus stack** (`enfuse-focus-stack`, suffix `-stack`, linear, float frames):
  1. `align_image_stack -l -m -a aligned_ {inputs}` (`-l`: the input is linear)
  2. `enfuse --blend-colorspace=identity --exposure-weight=0 --saturation-weight=0
     --contrast-weight=1 --contrast-edge-scale=0.3 --hard-mask -o {output} {files:aligned_*.tif}`

`--blend-colorspace=identity` makes 16-bit blending linear. By their help, enblend and enfuse 4.2
default to CIELUV for images with an ICC profile, and to identity for images without one and for all
float images. Arraw's linear TIFFs carry no profile, so identity is the documented default in 16
bits too; the option makes it explicit and covers a profile added by an intermediate tool. Float
frames are mixed in log(1 + v) even in identity space (measured 2026-12-20): a float blend keeps
equal values but is only approximately linear, with an error that grows with the difference between
the frames (6 % halfway between 0.12 and 0.61). Float stays the default (ADR 063 section 4).

### Real tools on linear data: what B11 verifies, and the fallbacks

**B11 result (2026-12-23):** every case below passes locally on the installed versions (enblend
and enfuse 4.2); CI has not run them yet. The focus stack was measured on frames whose out-of-focus
bands are a Gaussian blur of the sharp texture, by the Laplacian energy of a band relative to its
sharp frame: the blurred frames keep about 0.5 %, the result 103 %, 99 % and 85 % (top, middle,
bottom band). The default window contrast gives 100 %, 96 % and 82 %, and
`--contrast-edge-scale=0.3` adds 2 to 4 points, so it stays in the template. The bottom band keeps
less than the others. To find out whether linear data causes that, the stack was run by hand on
the exported frames (same steps, energy of the result against its inputs; this measure gives
103 %, 101 % and 87 % for the template, 3 points above the DNG-based one on the bottom band):

| Variant                              | Top    | Middle | Bottom |
|--------------------------------------|--------|--------|--------|
| template (linear frames)             | 1.030  | 1.009  | 0.874  |
| template + `--gray-projector=l-star` | 1.030  | 1.009  | 0.874  |
| gamma-encoded frames (v^(1/2.2))     | 1.029  | 1.001  | 0.847  |
| gamma-encoded, result decoded        | 1.030  | 1.001  | 0.848  |

`l-star` changes nothing (fallback (a) is not worth adding), and the gamma-encoded frames are no
better (2.7 points lower on the bottom band), so linear data is not the cause of the shortfall;
the image edge in the pyramid or the resampling of `align_image_stack -m` remain candidates. B11b
(masks from a perceptual projection) is not needed. The criterion is 0.81 of the sharp frame's
energy (see "`enfuse` contrast on linear data"), which the bottom band meets with 4 points to
spare.

The tools are installed in this container and on Linux CI; what is uncertain is their behaviour,
which the `[real]` tests (B11) verify; they skip when the programs are missing. What is
uncertain, from the tools' documentation as known here:
- **Hugin on float input.** As far as known, Hugin treats float (HDR) images as linear in its
  photometric model, which is why the presets ask for float frames. That `nona -r hdr`
  writes float layers and applies no response to float frames was measured to hold in this
  container (2026-12-20; in LDR mode it applies the output response and clips); B11 confirms it on
  CI. Not verified: that `cpfind` finds control points on dark linear float data (it maps the range
  for detection), and that `enblend` keeps float. Test: values in regions only one
  frame covers equal that frame's within 1 %, and the output sample format is float. Fallbacks,
  in order: the project's output mode set to HDR (`R1` on the p-line) or its response type set to
  linear if `-r hdr` is missing or not enough; then 16-bit frames (`linearDepth: 16`)
  **without `-r hdr`**. `pto_gen` marks only float frames as
  linear (`Rt1`), so with `-r hdr` 16-bit frames get a response curve (mean 0.327 became 0.140) and
  float layers, which `enblend` would mix in log(1 + v); without it they keep their values and
  their 16 bits (measured 2026-12-20).
- **Linear blending.** `--blend-colorspace=identity` must exist in the CI version (enblend 4.0
  lacks it). Test: enblend and enfuse blend two 16-bit linear frames linearly (a seam between
  two flat frames of values `a` and `b` stays within `[a, b]` and its midpoint is `(a + b)/2`
  within 1 %). Float frames are the exception: enblend and enfuse 4.2 mix them in log(1 + v)
  even in identity space (measured 2026-12-20), so a float blend is only approximately linear
  (equal values kept; 6 % error halfway between 0.12 and 0.61, growing with the difference between
  the frames). Accepted for the presets' default; B11 documents and tests it. Fallback if the
  option is missing: leave it out and rely on the default, once the same test shows that the
  default blends untagged 16-bit frames linearly; if 16-bit frames fail that test, float frames
  only, and the 16-bit fallback above is withdrawn.
- **`enfuse` contrast on linear data.** At one pixel all frames have about the same brightness, so
  a contrast measured on linear values should rank the frames as one measured on gamma-encoded
  values. In 16 bits the result stays linear because blending is linear (identity); in float it is
  only approximately linear (see "Linear blending"). Neither comes from `--hard-mask`: the mask is
  binary only at the finest pyramid level, and coarser levels still mix frames. Test: each band of the synthetic stack keeps
  at least 0.81 of its sharp frame's 3x3 Laplacian energy and at most 1.15 (out-of-focus bands are
  a Gaussian blur of the sharp texture), the blurred frames keep under 2 % (measured about 0.5 %),
  and in flat regions the result equals the frames' common value within 1 %. 0.81 is 90 % for an
  even mix (w²); under `--hard-mask` energy follows the share of pixels taken from the sharp frame,
  so it stands for about 81 % of the pixels. It is accepted because the measurements (see "B11
  result") put the weakest band at 0.85 and show that neither `l-star` nor gamma-encoded frames
  improve it, so the shortfall from 90 % does not come from linear data. Fallbacks, in
  order: (a) `--gray-projector=l-star`, which weighs on CIE L*, a perceptual projection, while
  blending the linear values (uncertain: what `enfuse` assumes for an untagged image); (b) masks
  computed on perceptual copies of the frames (`--save-masks`) and applied to the linear frames
  (`--load-masks`), which needs arraw to hand over both (contingent step B11b); (c) the focus
  stack in apply-settings mode, giving a TIFF instead of a DNG.
- **Option spelling.** `enfuse` 4.2 and later spell `--exposure-weight`; older ones
  `--wExposure`. `align_image_stack -l`, `nona -r hdr`, `--blend-colorspace` and
  `enfuse --save-masks`/`--load-masks` are in the help of the versions installed in the container
  (enblend and enfuse 4.2); B11 confirms each on CI with `--help` output and a test, and records
  the versions.

## Step order

The remaining steps, in the order the workflow runs them. A1 to A14 are done.

| # | Step | Plan | Opus |
|---|---|---|---|
| 1 | B0. ADR 063 and ADR 064: check the resolution, commit the docs | this | yes |
| 2 | B1. Tools, templates, modes (pure) | this | |
| 3 | B2. `external-tools.json` | this | |
| 4 | B3a. The config file lock, extracted | this | |
| 5 | B3b. The store | this | |
| 6 | L1. Linear camera-space rendering | linear-dng | yes |
| 7 | D0. libtiff in the build (gate: the libtiff headers) | linear-dng | |
| 8 | L2. Linear TIFF writing | linear-dng | |
| 9 | L3. Linear TIFF reading | linear-dng | |
| 10 | L4. Linear export settings and the batch | linear-dng | |
| 11 | D1. The linear DNG writer | linear-dng | yes |
| 12 | D2. A linear DNG reads back as a raw | linear-dng | review |
| 13 | D3. DNG as an ordinary export | linear-dng | |
| 14 | L5. CLI: linear formats | linear-dng | |
| 15 | L6. App: linear formats | linear-dng | |
| 16 | L7. Python and docs | linear-dng | |
| 17 | B4. Frame modes: capture exposure, preflight, frame recipes | this | yes |
| 18 | B4b. Capture overrides in exported metadata | this | |
| 19 | B5. Running a step: process helper and fake tool | this | yes |
| 20 | B6. The result's sidecar: provenance and initial state | this | |
| 21 | B7c. Placing the result | this | |
| 22 | B7a. The run | this | |
| 23 | B7b. The linear result | this | yes |
| 24 | B8. CLI: `tool` | this | |
| 25 | B9. App: the run on a worker | this | review |
| 26 | B10. App: Merge ▸ and the run dialog | this | |
| 27 | B10b. App: the custom-tool dialog | this | |
| 28 | B11. Real tools, CI and docs | this | |
| 29 | B11b. Masks from a perceptual projection (only if B11 needs it) | this | yes |
| 30 | D4. An embedded preview in the DNG (optional; parked unless asked) | linear-dng | |

B1 to B3b and L1 need neither libtiff nor the other linear steps, so they come first. B5, B6 and
B7c depend on no L or D step and may run earlier if the workflow stops at D0's gate.

## Steps

The conventions of `export-batch-plan.md` apply: the build and both suites, `just format-check`,
a review, then a commit. Each step is independently buildable.

### B0. ADR 063 and ADR 064: check the resolution, commit the docs (docs only)

- The architect revised ADR 063 and drafted ADR 064 on 2026-12-20; the review of that day was
  resolved the same day (linear-dng-plan.md, "Review resolution"). B0 checks that every resolved
  finding is reflected consistently in ADR 063, ADR 064, this plan, linear-dng-plan.md and
  `external-tools-plan.md` (ids, step order, test names), fixes wording only, and commits the
  docs with the review. Both ADRs stay proposed. No new design.
- Acceptance: no contradiction between the five documents; `git diff` touches `docs/` only.
- Use Opus with medium effort.

### B1. Tools, templates, modes and built-in presets (pure)

- `include/ExternalTools.h`, `src/core/ExternalTools.cpp`:
  - `FrameMode {Original, IgnoreSettings, ApplySettings, Linear}`, `tokenOf`, `parseFrameMode`;
  - `ExternalToolKind`, `ToolStep {std::vector<std::string> argv}`, `ExternalTool` (the fields of
    "Templates"), `builtInExternalTools()`;
  - `Placeholders {inputs, first, output, workdir}` and `expandStep(step, placeholders,
    listFiles)`; `listFiles` is a callback, so the function stays pure; escapes; `{files:}` with
    no match throws, naming the pattern;
  - `validateTool` (the rules of "Templates");
  - `findPrograms(tool, searchPaths)`;
  - `cmdArgumentProblem(argument)` (the Windows check; pure, tested on every OS).
- **Tests** (`tests/test_ExternalTools.cpp`, `[tools]`):
  - "{inputs} expands to one relative name per frame, in order";
  - "A scalar placeholder may sit inside an argument; a list placeholder may not";
  - "{{ and }} give literal braces; a lone brace is invalid";
  - "{files:PATTERN} expands to the matching files, sorted; no match is a failure naming it";
  - "An unknown placeholder, a step without a program, or a tool without {output} is invalid";
  - "A default mode outside the accepted modes, or an unknown mode, is invalid";
  - "Arguments with spaces and non-ASCII characters pass through unchanged, as UTF-8";
  - "The built-in tools are valid, linear only, and each writes {output}";
  - "An argument with a cmd metacharacter is reported";
  - "findPrograms finds a program in a search path before PATH, and reports a missing one".
- Size: about 500 lines.

### B2. `external-tools.json` (pure: text in, text out)

- `src/core/ExternalToolsJson.{h,cpp}` (private), mirroring `ExportPresetsJson`:
  - `externalToolsVersion = 1`, `externalToolsFileName`;
  - `{"arraw": "external-tools", "version": 1, "searchPaths": {"linux": […], "windows": […],
    "macos": […]}, "workRoot": "…", "tools": [{"name", "kind", "suffix", "resultExtension",
    "modes": ["apply-settings", …], "defaultMode", "linearDepth", "steps": [[…argv…], …]}]}`;
  - absent `modes` means `["apply-settings"]`, absent `defaultMode` the first accepted mode,
    absent `resultExtension` `"tif"`, absent `linearDepth` 32 (frozen defaults of version 1);
  - unknown keys kept, unusable entries kept verbatim, names folded with `presetNamesEqual`,
    1 MiB limit, newer files read with a warning.
- `Diagnostics.h`: `ExternalToolUnusable`, `ExternalToolsUnreadable`.
- Fixtures (frozen): `tests/fixtures/config/external-tools/v1/complete.json`, `v1/minimal.json`.
- **Tests** (`tests/test_ExternalToolsJson.cpp`, `[tools][json]`):
  - "A file written and read back is the same";
  - "Absent modes, extension and depth read as the version-1 defaults";
  - "An unknown key is reported and kept on write";
  - "A tool with an invalid template or an unknown mode is unusable and kept verbatim";
  - "Names that fold alike: the first is used";
  - "A newer file is read with a warning";
  - "Not JSON, the wrong topic, or over 1 MiB is unreadable";
  - `[versions]` "Every stored version of the tools file is still read".
- Size: about 500 lines.

### B3a. The config file lock, extracted (no behaviour change)

- Unchanged: extract `src/core/ConfigFileLock.{h,cpp}` from `ExportPresetStore.cpp`: create the
  directory, `QLockFile` with 2 s, re-read through a callback, refuse newer and unreadable files,
  `QSaveFile`. `ExportPresetStore` uses it.
- **Tests:** `test_ExportPresetStore.cpp` and the `[cli]` export-preset cases pass unchanged.
- Size: about 250 lines, mostly moved.
- Note: `entryBefore` in `ExportPresetsJson.cpp` breaks ties by the name as written, so writing the
  file can change which of two presets with names that fold alike is used; fix it in a separate
  commit with a write-and-read-again test, not inside B3a, which changes no behaviour.

### B3b. The store

- Unchanged: `ExternalToolStore` (`standard()`, `file()`, `read(log)`, `load`, `save`, `remove`,
  `setAside`); built-ins cannot be saved over or removed; a file tool with a built-in's name is
  shadowed.
- **Tests** (`tests/test_ExternalToolStore.cpp`, `[tools][store]`):
  - "A missing file reads as the built-ins alone and is not created";
  - "Save creates the file; load finds the tool whatever the case";
  - "A built-in cannot be saved over or removed";
  - "A newer or unreadable file is never written";
  - "Two stores do not lose each other's saves";
  - "The search paths of this platform are read".
- Size: about 350 lines.

### B4. Frame modes: capture exposure, preflight and frame recipes (risky: exposure and colour semantics)

Settled in B4 (architect, 2026-12-21): `planFrames` adds one entry to `FramePlan::warnings`, never
a problem, naming the RAW frames without lens corrections of a panorama in linear or apply settings
(Risks, "Frames without lens corrections"); not for ignore settings or original, where they cannot
be turned on per frame, not for focus stacks or custom tools, whose frames share their vignetting,
and not for JPEG, PNG or TIFF frames.

- `include/ExternalToolRun.h` (first part), `src/core/ExternalToolRun.cpp`:
  - `CaptureExposure {exposureTime, fNumber, iso, brightness}` and
    `captureExposureOf(const ExifInfo&)`, which gives the exposure or the fields that are missing;
  - `FrameProblem {frame, reason, detail}` with the reasons of "Linear frames" and
    `SidecarUnreadable`;
  - `FramePlan {mode, frameExposure (EV per frame), headroom, reference, whiteBalance (Custom),
    commonExposure (the darkest frame's triple), resultExposure, problems}` and
    `planFrames(mode, kind, frames (Photo and ExifInfo each), reference)`;
  - `toolFrame(const Photo& frame, const FramePlan&) -> Photo` for linear (reset; own lens, noise
    reduction and demosaic; the plan's white balance; the frame's Exposure); the identity for
    apply settings; not used for the others;
  - `frameSpecOf(mode, tool) -> ExportSpec` (section "Frame modes"; linear: `LinearCamera`, TIFF,
    the tool's depth; rendered modes: 16-bit Adobe RGB TIFF).
- **Tests** (`tests/test_ExternalToolRun.cpp`, `[tools][frames]`):
  - "Capture brightness is log2(t·ISO/N²), and a missing field is named";
  - "A field no frame records is left out with a warning; one missing from some frames fails";
  - "Frames one stop apart get Exposures 0 and −1, and the headroom is the reference's distance
    from the darkest";
  - "Equal exposures give every frame 0 and no headroom";
  - "The result's Exposure is the reference's plus the headroom, clamped with a warning";
  - "A frame without an f-number fails preflight, naming it";
  - "A JPEG fails linear preflight; frames of two cameras fail it";
  - "A spread over 5 EV fails; a focus stack of two sizes fails";
  - "A linear frame keeps its own noise reduction, lens corrections and demosaic";
  - "Every linear frame takes the reference's white balance; As Shot becomes its temperature"
    (the applied multipliers' temperature; the reference's own frame keeps a unity
    `whiteBalanceDelta`);
  - "A result's Exposure within the range gives no warning, whatever its headroom";
  - "A panorama frame without lens corrections gives a notice, not a problem";
  - "Tone, crop, spots, masks and the frame's own Exposure are dropped from a linear frame";
  - "ignore-settings reads no sidecar and ignores the open shot's document; apply-settings uses
    the active state; neither filters by marks";
  - "The specs carry the capture group only".
- Size: about 550 lines. **Risky:** exposure and white-balance semantics. Use Opus.

### B4b. Capture overrides in exported metadata

- `include/ImageExport.h`: `CaptureOverrides {exposureTime, fNumber, iso, focalLength,
  focalLength35mm}` (all optional), `ExportMetadata::overrides`. The exposure triple and
  `focalLength` replace the source's; `focalLength35mm` is written **only when the source has
  none**. Applied with the capture group only. Nothing else sets them, so ordinary exports do not
  change.
- `include/ExportBatch.h`: `ExportItem::captureOverrides`, passed on by `exportPhoto`.
- `src/core/MetadataEmbedding.cpp`: the writes, EXIF and XMP twins, beside the capture table.
- **Tests** (`test_ImageExport.cpp`, `test_ExportBatch.cpp`, `[export][metadata]`):
  - "A given 35 mm focal length is written when the source has none";
  - "The source's own 35 mm focal length wins";
  - "An exposure override replaces the source's ExposureTime, FNumber and ISO";
  - "An item's overrides reach its file only";
  - "Without overrides, the metadata is unchanged".
- Size: about 250 lines.

### B5. Running a step: the process helper and the fake tool (risky: processes and cancellation)

- `src/core/ToolProcess.{h,cpp}` (private): `runToolStep(argv, workdir, logFile, cancel) ->
  ToolStepResult {exitCode, crashed, cancelled, notStarted, logTail}`. `QProcess` with no shell,
  UTF-8 arguments, the working directory, the environment inherited, stdout and stderr merged into
  the log with a header line per step; `waitForFinished(100)` in a loop that checks cancellation,
  then `terminate()` and after 2 s `kill()`. On Windows, a `cmd`, `.bat` or `.cmd` program runs as
  `cmd /d /s /c …` after `cmdArgumentProblem` passes every argument (B1).
- `tests/support/FakeTool.cpp`: `arraw-fake-tool` (`copy`, `merge`, `fail`, `sleep`, `args`), its
  path passed as `ARRAW_FAKE_TOOL`.
- **Tests** (`tests/test_ToolProcess.cpp`, `[tools][process]`):
  - "Arguments reach the program exactly, spaces and non-ASCII included";
  - "The step runs in the working folder";
  - "stdout and stderr go to the log, a header per step";
  - "A non-zero exit is reported with the end of the log";
  - "A program that cannot be started is named";
  - `[windows]` "A batch file with a metacharacter in an argument is not started";
  - `[slow]` "Cancelling stops a running step within a few seconds".
- Size: about 450 lines. **Risky:** process lifetime, blocking waits, cancellation from another
  thread. Use Opus.

### B6. The result's sidecar: provenance and initial state

- `include/Sidecar.h`:
  - `Provenance {std::vector<std::filesystem::path> sources; std::string tool;}`;
  - `SidecarContents::provenance` (optional);
  - `writeResultSidecar(const Photo& result, const Provenance&, bool withState)`: under the
    sibling lock; refuses when a sidecar exists; writes the provenance and, with `withState`, the
    photograph's develop state.
- `src/core/Sidecar.cpp`: `xmpMM:Ingredients` as an `rdf:Bag` of `stRef:filePath`, relative to
  the result with `/` separators; `arraw:derivedBy`; the `stRef` namespace; no version bump (ADR
  051: optional keys); later develop and marks writes keep both keys.
- **Tests** (`test_Sidecar.cpp`, `[sidecar][provenance]`):
  - "Provenance written and read back is the same";
  - "Provenance is kept by a later develop write and a marks write";
  - "Sources are stored relative to the result";
  - "A sidecar without provenance reads as none";
  - "A foreign xmpMM:Ingredients is read";
  - "A result sidecar is never written over an existing one";
  - "The initial state is written with the provenance";
  - the frozen sidecar fixtures still read unchanged.
- Size: about 400 lines.

### B7c. Placing the result (split from B7a)

- `src/core/ResultPlacement.{h,cpp}` (private): `placeResult(file, folder, stem, suffix,
  extension) -> path` as in "Placing the result": the first free stem (no entry of that stem,
  case-insensitively, sidecars included), the no-replace move, and across file systems the hidden
  copy `.arraw-result-<random>` then the no-replace rename (`MoveFileExW` without replacement;
  `link` and `unlink`; an `O_CREAT | O_EXCL` placeholder where links are unsupported). A name taken
  meanwhile gives the next number. Seams: force the copy path; force "links unsupported"; a hook
  that takes the chosen name before the move.
- **Tests** (`tests/test_ResultPlacement.cpp`, `[tools][place]`):
  - "A name whose stem any file or sidecar has is taken: the result gets the next _N";
  - "Stems compare case-insensitively";
  - "A result name taken between choosing and moving is not overwritten" (a seam);
  - "The move across file systems goes through a hidden copy" (a seam forcing the copy path; a
    real second file system when the test finds one, else skipped);
  - "Without hard links an exclusive placeholder keeps the name" (a seam);
  - "A failed copy leaves no hidden file behind";
  - "Non-ASCII names are placed intact".
- Size: about 300 lines.

### B7a. The run

- `include/ExternalToolRun.h` (second part):
  - `ExternalToolJob {tool, mode (optional: the tool's default), frames (paths), documents (the
    open shot's, optional), reference, programs, workRoot, keepWorkdir, devicePolicy,
    deviceFactory}`;
  - `ToolProgress {phase (HandingOver, Running, Importing), index, count, label, fraction}`;
  - `ExternalToolResult {result, workdir (kept or empty), log, frames (ExportFileResult),
    problems (preflight), failedStep, error, cancelled, warnings}`;
  - `runExternalTool(job, onProgress, log, cancel)`.
- The sequence of "The design in one page", steps 1 to 9, for every mode but linear, which is
  refused with `std::invalid_argument` until B7b. The result is placed with `placeResult` (B7c).
  A mode the tool does not accept, fewer frames than its kind needs, a repeated frame path (the
  comparison `runExportBatch` uses), or an invalid tool throw `std::invalid_argument`; nothing
  else throws. The open shot's document is passed to the batch only in apply settings (and
  linear, B7b).
- **Tests** (`tests/test_ExternalToolRun.cpp`, `[tools][run]`, with `arraw-fake-tool` and fixture
  DNGs and PNGs):
  - "apply-settings hands over 16-bit Adobe RGB TIFFs developed with each shot's settings";
  - "ignore-settings hands over the shots at their defaults, even the open shot with unsaved
    edits";
  - "original hands over copies of the files, and the sources are untouched";
  - "A run runs the steps in order and places the result beside the first source";
  - "A repeated frame is refused before anything is written";
  - "A shortage of free space fails before any frame, saying how much and where" (the estimate
    of step 2);
  - "The device is released before the first tool step" (a counting fake factory);
  - "The result's sidecar lists the sources and the tool";
  - "A failing step stops the run, keeps the working folder and names the step and the log";
  - "A missing {output} is a failure";
  - "An unreadable sidecar fails its frame and the run, before any step";
  - "A preflight failure writes nothing";
  - `[slow]` "Cancelling during a step stops it, leaves no result and deletes the working folder";
  - "The working folder is deleted after success or cancel unless kept";
  - "A working folder that cannot be deleted after a cancel is reported, not thrown" (open item 1:
    on Windows a cancelled step's children can outlive it);
  - "Progress goes through handing over, running and importing in order".
- Size: about 450 lines.

### B7b. The linear result (risky: colour)

- `src/core/ExternalToolRun.cpp`: linear frames as in "Linear frames" (the plan's per-frame
  Exposure through the batch edit, the capture overrides per item); after the steps,
  `readLinearTiff` and the DNG writer as in "The linear result"; `writeResultSidecar` with the
  initial state.
- **Tests** (`test_ExternalToolRun.cpp`, `[tools][run][linear]`, the fake tool's `merge` copying
  the first frame):
  - "Linear frames are camera-space TIFFs at the darkest frame's exposure, with its EXIF exposure";
  - "A linear run returns a DNG that arraw opens with the reference's camera and white balance";
  - "The result's EXIF has the darkest frame's ExposureTime, FNumber and ISO, and the reference's
    other capture fields";
  - "A result used as a frame of a second merge is matched by its own EXIF";
  - "Blown pixels of an auto-white-balanced series reach the result without a cast";
  - "The result opens as bright as the reference: Exposure E_ref plus the headroom, and the DNG's
    BaselineExposure the same";
  - "The result opens with the reference's base look and noise reduction off";
  - "A frame without capture exposure fails the run before any step";
  - "Transparent result pixels become black".
- Size: about 400 lines. **Risky:** colour and exposure end to end. Use Opus.

### B8. CLI: `tool`

- `src/cli/ToolCommand.{h,cpp}` (new), a row in `Command.cpp`, in `arraw-cli-core`:
  - `list`: names on stdout, built-ins marked, default and accepted modes, missing programs on
    stderr;
  - `show NAME`: the tool as JSON;
  - `run NAME FILES…`: inputs expanded as `export` expands them (at least the tool's minimum);
    `--mode` (a token the tool accepts; default the tool's); `--reference` (one of the inputs;
    default the first); `--keep-workdir`; device flags through
    `addDeviceOptions`/`parseDeviceOptions`/`policyOf`; the result's path on stdout, progress and
    notices through the log; preflight problems listed one per line, and `FramePlan::warnings`
    (which already include B4's notice of panorama frames without lens corrections) as notices;
  - exit codes: 0 success; 1 the run failed (preflight included); 2 usage (an unknown tool,
    missing programs, a mode the tool does not accept, too few inputs, an input given twice).
- **Tests** (`tests/test_Cli.cpp`, `[cli][tools]`, `ARRAW_CONFIG_DIR` holding a fake-tool tool):
  - "tool list shows the built-ins and the file's tools with their modes";
  - "tool show prints a tool as JSON that reads back";
  - "tool run prints the result's path and writes it beside the first input";
  - "--mode picks an accepted mode; one the tool does not accept is a usage error";
  - "--reference must be one of the inputs";
  - "Too few inputs, or an input given twice, is a usage error";
  - "An unknown tool, or one whose programs are missing, is a usage error naming them";
  - "A preflight failure exits 1 and names the frames";
  - "A failing tool exits 1 and names the log";
  - "The top-level help lists tool".
- `tests/cli/ExpectExit.cmake`: an unknown tool exits 2 and loads no platform.
- Size: about 500 lines.
- Note (review finding 6): B8 also touched `include/Diagnostics.h`, `src/core/Diagnostics.cpp`,
  `src/cli/StreamDiagnostics.cpp` and `src/app/DebugLog.cpp`. It added six notices:
  `ExternalToolProgress`, `ExternalToolFrameRejected`, `ExternalToolFailed` (the subject is the
  log; the second value is `cancelled` when cancelled), `ExternalToolWarning`,
  `ExternalToolProgramsMissing` and `ExternalToolWorkdirKept`. B9 and B10 reuse these notices
  instead of adding new ones.

### B9. App: the run on a worker

- Decided here: the behaviour of a second Ctrl+C (review finding 3). *(proposed by B9's
  implementer, 2026-12-22; the user may overrule)* The app never orphans a step: destroying
  `ExternalToolQueue` cancels the run and waits for it (the frame being handed over, then
  terminate and kill after 2 s, then the working folder's clean-up). The CLI keeps option (b):
  the handler stays installed, one Ctrl+C is a cancel that ends within seconds, and on Linux and
  macOS a second one has no further effect. The Windows CRT resets SIGINT before the handler, so
  there a second Ctrl+C still ends arraw at once; that goes with the Windows open items (process
  tree, group).
  No CLI change in B9.
- Unchanged: `src/app/ExternalToolQueue.{h,cpp}` (`arraw-app-core`): one worker thread and one job
  at a time, others queued; the app's policy and factory in each job; `enqueue(job) -> id`,
  `cancel(id)`; results and progress through callbacks on the worker, as `ExportQueue`'s.
- **Tests** (`tests/test_ExternalToolQueue.cpp`, `[app][tools]`):
  - "A queued run reports progress and its result";
  - "Cancelling the running job stops the tool and reports cancelled";
  - "Destroying the queue stops a running tool and returns";
  - "A CPU-only policy runs without asking for a device".
- Size: about 400 lines. **Risky:** a worker, a subprocess and cancellation at destruction. Use
  Opus for the review.

### B10. App: Merge ▸ and the run dialog

- `FilmStrip::setMergeMenuFiller`; **Merge ▸** in the context menu and the File menu, filled from
  `ExternalToolStore::standard()` when it opens: each tool an action, disabled with a tooltip for
  missing programs or too few selected shots; a separator, **Manage Tools…** (B10b) and **Edit
  Tools File…** (secondary).
- Choosing a tool: the reference is the open shot when it is selected, else the first; the open
  shot's pending edit is finished and the shot is passed as its document. A tool that accepts one
  mode runs at once; one that accepts more opens `ExternalToolRunDialog` (the mode, the default
  selected and a line saying what each means; the reference; Run). A preflight failure lists the
  frames and reasons; `FramePlan::warnings` (which already include B4's notice of panorama frames
  without lens corrections) are listed as notices.
- The status line shows "Merging 5 shots with Hugin panorama: running cpfind (2 of 7)…" with
  Cancel. On success: `refreshFolder()`, then the result is selected (see below). On failure: a warning with the
  failed step and **Show Log**.
- Closing the window cancels the running run first and shows a "stopping" state:
  `ExternalToolQueue`'s destructor may wait for a frame render plus up to 2 s. Answering "Wait" on
  the unfinished-exports question also cancels the merges (only the exports are waited for), and
  no new merge starts while the window is closing.
- A seam, `setExternalToolPrompts`, lets tests skip the message boxes and the dialog.
- Decided here: the result is selected, not made active. *(proposed by B10's implementer,
  2026-12-23; the user may overrule)*: on success the result is selected
  (`FilmStrip::selectWhenListed`) and the open photograph stays open, so no unsaved-edits question
  comes at the end of a long run.
- Deferred to B10b: **Manage Tools…** (the menu has **Edit Tools File…** only until then).
- **Tests** (`tests/test_MainWindowExternalTools.cpp`, `[app][window][tools]`):
  - "Merge lists the tools, the built-ins first";
  - "Merge is disabled for one shot, and a tool with missing programs is disabled with the reason";
  - "A tool with several modes asks for one, its default selected";
  - "Merging selected shots writes the result beside the first and selects it";
  - "The open shot is the reference when it is selected, and goes with its unsaved edits";
  - "A preflight failure lists the frames";
  - "A failing tool shows the step and offers the log";
  - "Cancel stops the run and leaves no result";
  - "Closing the window during a merge stops it, then closes";
  - "Notices of a run are shown".
- Size: about 600 lines.

### B10b. App: the custom-tool dialog

- `src/app/ui/ExternalToolsDialog.{h,cpp}` (new), opened by **Manage Tools…**: the built-ins
  read-only; the custom tools editable: name, kind, steps (program and arguments, with a list of
  the placeholders), suffix (proposed `-<slug>`), result extension, accepted modes and the default
  one, linear depth; add, duplicate, remove; a check that each program can be found; validation
  messages from `validateTool`. It writes through `ExternalToolStore`.
- **Tests** (`tests/test_ExternalToolsDialog.cpp`, `[app][tools][dialog]`):
  - "Built-ins are listed and cannot be edited or removed";
  - "A new tool is saved and appears in Merge";
  - "An invalid template shows the reason and cannot be saved";
  - "Duplicating a built-in makes an editable copy";
  - "A missing program is marked".
- Decided here, *(proposed by B10b's implementer, 2026-12-23; the user may overrule)*:
  - tools whose steps the editor cannot write back (an empty argument, or one with a line break) are
    shown read-only, with Duplicate disabled; they are changed in the tools file;
  - unsaved edits are dropped without asking when the row changes, on Add, Duplicate and Close;
  - Remove does not confirm;
  - steps are edited one argument per line, with a blank line between steps, so an empty argument
    or one containing a newline cannot be written (edit the file for those), and trailing spaces
    are kept as typed.
- Size: about 550 lines.

### B11. Real tools, CI and docs

- `tests/support/SyntheticScenes.{h,cpp}`: frames made at test time with the DNG writer, so
  nothing large is committed: three overlapping crops of a textured scene, about 600 by 400, one of
  them a stop darker with its EXIF saying so; three frames of one scene, each with another band
  sharp; EXIF from `exif-32x24.dng` with the capture overrides (focal length, exposure).
- `tests/test_ExternalToolsReal.cpp` (`[tools][real][slow]`), skipping when the programs are
  missing, failing instead under `ARRAW_REQUIRE_MERGE_TOOLS=1`:
  - "The tools on PATH accept the options the built-ins use" (`--blend-colorspace`, `nona -r`,
    `align_image_stack -l`, `--exposure-weight`; versions logged);
  - "nona remaps linear float frames without changing their values, and keeps float";
  - "nona without `-r hdr` remaps 16-bit linear frames without changing their values, and keeps
    16 bits" (the fallback's path);
  - "enblend keeps the values of regions one frame covers";
  - "enblend and enfuse blend 16-bit linear frames linearly" (identity blend space);
  - "enblend and enfuse mix two float frames in log(1 + v)": two flat frames blended across a seam
    (enblend) and by weights (enfuse), with well-separated values and a different ratio per
    channel (one channel 0.12 and 0.61). The mixing weight recovered from log(1 + v) is the same
    in all channels within 0.001, while the weight recovered from the linear values differs
    between channels by more than that; where the weight is one half, the 0.12/0.61 channel is
    about 6 % below the linear mean (0.343 against 0.365). Second check: for two values 5 % apart
    the midpoint is within 1 % of the linear mean. (Documents the accepted float error, ADR 063
    section 4.)
  - "The Hugin preset stitches three overlapping linear frames into a wider linear DNG";
  - "Frames a stop apart come out matched: no step above 2 % across the seam";
  - "align_image_stack -l keeps linear frames linear";
  - "The focus-stack preset takes each band from the frame in which it is sharp" (at least 0.81 of
    the sharp frame's Laplacian energy: 90 % for an even mix, w², and about 81 % of the pixels
    under `--hard-mask`; measured 0.85 at worst, see "B11 result");
  - "In flat regions the focus stack equals the frames' common value within 1 %";
  - "pto_gen reads a sensible field of view from an arraw frame".
- Tune the built-in templates until these pass, in the order of the fallbacks in "Real tools on
  linear data"; if `enfuse` fails on linear data, try fallback (a) (tried in B11: no change),
  then B11b.
- `.github/workflows/ci.yml`: `ARRAW_REQUIRE_MERGE_TOOLS: "1"` in the Linux test job.
- Docs: ADR 063 accepted; `external-tools-plan.md` steps 1 and 4 done (CI has not run
  yet); `desired-features.md`
  ("What it is not": Arraw hands frames to external tools); README and ADR 006 (`tool`);
  `parked-ideas.md` (External editors: the apply-settings mode, templates and tool detection are
  reusable).
- Size: about 450 lines. **Note:** needs the merge tools, which are in the container and on CI.

### B11b. Masks from a perceptual projection (contingent; risky)

Only if B11 shows that `enfuse` ranks contrast badly on linear data and `--gray-projector=l-star`
does not fix it.
- `{inputs:perceptual}`: arraw also hands over a perceptual copy of each linear frame (the linear
  values encoded with the working space's gamma of 2.2, no tone curve). The focus-stack preset
  computes masks on those (`enfuse --save-masks`) and blends the linear frames with them
  (`--load-masks`).
- **Tests:** the B11 focus-stack cases pass with the new template.
- Size: about 300 lines. Use Opus.

## Files touched

| Step | Files |
|---|---|
| B0 | `docs/adr/063-…`, `docs/adr/064-…`, `docs/ideas/external-tools-plan.md`, `docs/ideas/external-tools-hook-plan.md`, `docs/ideas/linear-dng-plan.md`, the two 2026-12-20 reviews in `docs/reviews/` |
| B1 | `include/ExternalTools.h`, `src/core/ExternalTools.cpp` (new); `CMakeLists.txt`; `tests/test_ExternalTools.cpp` (new), `tests/CMakeLists.txt` |
| B2 | `src/core/ExternalToolsJson.{h,cpp}` (new); `include/Diagnostics.h`, `src/core/Diagnostics.cpp`; `tests/fixtures/config/external-tools/v1/*.json`; `tests/test_ExternalToolsJson.cpp` (new) |
| B3a | `src/core/ConfigFileLock.{h,cpp}` (new), `src/core/ExportPresetStore.cpp`; `CMakeLists.txt` |
| B3b | `src/core/ExternalToolStore.cpp` (new), `include/ExternalTools.h`; `tests/test_ExternalToolStore.cpp` (new) |
| B4 | `include/ExternalToolRun.h`, `src/core/ExternalToolRun.cpp` (new); `tests/test_ExternalToolRun.cpp` (new) |
| B4b | `include/ImageExport.h`, `include/ExportBatch.h`, `src/core/ExportBatch.cpp`, `src/core/MetadataEmbedding.cpp`; `tests/test_ImageExport.cpp`, `tests/test_ExportBatch.cpp` |
| B5 | `src/core/ToolProcess.{h,cpp}` (new); `tests/support/FakeTool.cpp` (new), `tests/test_ToolProcess.cpp` (new), `tests/CMakeLists.txt` |
| B6 | `include/Sidecar.h`, `src/core/Sidecar.cpp`; `tests/test_Sidecar.cpp` |
| B7c | `src/core/ResultPlacement.{h,cpp}` (new), `CMakeLists.txt`; `tests/test_ResultPlacement.cpp` (new), `tests/CMakeLists.txt` |
| B7a | `include/ExternalToolRun.h`, `src/core/ExternalToolRun.cpp`; `tests/test_ExternalToolRun.cpp` |
| B7b | `src/core/ExternalToolRun.cpp`; `tests/test_ExternalToolRun.cpp` |
| B8 | `src/cli/ToolCommand.{h,cpp}` (new), `src/cli/Command.cpp`, `CMakeLists.txt`; `tests/test_Cli.cpp`, `tests/cli/ExpectExit.cmake`, `tests/CMakeLists.txt` |
| B9 | `src/app/ExternalToolQueue.{h,cpp}` (new), `CMakeLists.txt`; `tests/test_ExternalToolQueue.cpp` (new) |
| B10 | `src/app/ui/FilmStrip.{h,cpp}`, `src/app/ui/MainWindow.{h,cpp}`, `src/app/ui/ExternalToolRunDialog.{h,cpp}` (new); `tests/test_MainWindowExternalTools.cpp` (new), `tests/CMakeLists.txt` |
| B10b | `src/app/ui/ExternalToolsDialog.{h,cpp}` (new), `src/app/ui/MainWindow.cpp`; `tests/test_ExternalToolsDialog.cpp` (new) |
| B11 | `tests/support/SyntheticScenes.{h,cpp}` (new), `tests/test_ExternalToolsReal.cpp` (new); `.github/workflows/ci.yml`; the built-in templates in `src/core/ExternalTools.cpp`; `docs/adr/063-…`, `docs/adr/006-…`, `docs/ideas/external-tools-plan.md`, `docs/desired-features.md`, `docs/ideas/parked-ideas.md`, `README.md` |
| B11b | `src/core/ExternalTools.cpp`, `src/core/ExternalToolRun.cpp`; tests |

## Risks

- **The Hugin chain on real photographs.** `cpfind` may find too few control points on thin
  overlaps or on dark linear data; `pto_gen` guesses 50° without a focal length (B4b writes the
  35 mm one where Arraw knows it). Users can duplicate a built-in and adjust it. B11 pins a
  working default on synthetic frames only.
- **Frames without lens corrections.** A panorama of frames whose vignetting was not corrected
  shows seams, since the preset does no photometric optimisation. The app lists frames without
  lens corrections as a notice when the run ends (refused, failed or succeeded), since the
  built-ins accept only linear and never open the run dialog; the CLI lists them as well. The
  user turns the corrections on or accepts it.
- **`enfuse` on linear data** and **Hugin on float data**: see "Real tools on linear data".
- **Disk use.** Float linear frames are 12 bytes per pixel: a 30-frame panorama of 24 MP frames is
  8.6 GB, plus intermediates. The free-space check fails early; `workRoot` moves the folder.
  On many Linux systems `/tmp` is a RAM-backed tmpfs, or is cleaned at boot or by
  `systemd-tmpfiles`, so a log kept after a failure may disappear; `workRoot` is the fix.
- **Panorama borders** become black in the DNG; cropping is the user's job (`--crop=AUTO` should
  remove most of them; B11 checks).
- **Lens corrections on a merged result.** The DNG carries the reference's lens in EXIF; a user who
  turns lens corrections on for a panorama corrects it again. The sidecar's `arraw:derivedBy`
  makes a later guard possible; parked.
- **Windows.** `.exe` lookup through `findExecutable`; `cmd` arguments checked; the fake tool is
  compiled, so the unit tests run there. The real tools are not tested on Windows.

## Review resolution (ADR 063, round 1, 2026-12-19)

Findings 1 and 2 needed the user; the 2026-12-20 decisions supersede them. The decider's nine
technical points (findings 3 to 11) are applied:

1. *Baseline of the linear base look.* Superseded: linear frames carry no base look, and the result
   is a DNG developed with one (decision 2). Rendered modes use the shot's own look or its default.
2. *"Exposure matched" assumed manual exposure.* Superseded: capture-EV matching (decision 3); the
   claim is gone from the ADR.
3. *Stale sidecar.* A name is free only when no entry of that stem exists, sidecars included; the
   result's sidecar is written fresh and never over an existing one ("Placing the result", B6, B7c).
4. *`cmd /c` parsing.* `cmd /d /s /c`, every argument checked for metacharacters, the step refused
   before it starts ("Templates", B1, B5).
5. *The frames' `ExportSpec`.* Fixed per mode: sidecars read or not, no snapshot, filter all,
   capture group only, no sidecars written ("Frame modes").
6. *Cross-file-system move.* Arraw's own: a hidden copy in the destination, then a no-replace
   rename, with a seam and a second-file-system test ("Placing the result", B7c).
7. *Free-space check.* Best effort, with factors per kind (4, 3, 2) and a destination check.
8. *Grammar gaps.* `{{`/`}}`; `{files:}` with no match fails the step; the stored suffix wins.
9. *Absolute or relative.* `{inputs}`, `{first}`, `{output}` relative to the working folder;
   `{workdir}` absolute.
10. *Cancel and kept folders.* Cancel deletes the folder (unless kept); failure keeps it; the
    tmpfs note is in the Risks and the ADR's consequences.
11. *Nits.* The ADR's device sentence corrected; B8 has no `path` and uses `tool`; B10's
    *Edit Tools File…* is secondary; the stale hidden-folder text is gone from this plan.

## Open questions — answered (user, 2026-12-19)

1. Provenance: `xmpMM:Ingredients` plus `arraw:derivedBy`.
2. Working folder: the system temporary location, with a free-space check; kept on failure,
   removed on success.
3. CLI: `tool run NAME`, `tool list`, `tool show NAME`.
4. Custom tools in the app: a dialog (B10b); *Edit Tools File…* secondary.
5. Frame encoding: Adobe RGB 16-bit (now that of the rendered modes).
6. Frame base look: `linear`. Superseded on 2026-12-20: linear frames have none; rendered modes use
   the shot's.

## Decisions (user, 2026-12-20)

1. The linear DNG round trip comes now, before B4; linear TIFF and DNG are ordinary formats.
2. The built-in presets take linear camera-space frames and return a linear DNG with the
   reference's matrices, neutral and EXIF; the base look applies to the result.
3. Capture-EV matching on top of the reference's Exposure; frames without the metadata fail
   preflight.
4. Four frame modes; each tool declares a default and the accepted ones; the built-ins are linear
   only; the result follows the mode.
5. The earlier answers stand.

## Review resolution (round 2, 2026-12-20)

The review of the re-plan (`docs/reviews/claude-opus-5-5_2026-12-20_linear-dng-plan.md`) is
resolved in linear-dng-plan.md, "Review resolution". In this plan: neutralised blown pixels and
their limit ("Linear frames"); `--blend-colorspace=identity` and `nona -r hdr` in the built-ins,
with tests and fallbacks ("Real tools on linear data", B11); the focus-stack test reworded; B7c
split from B7a; the darkest frame's exposure in the result's EXIF (B7b); the 16-bit quantisation
note ("The linear result"); repeated frames refused (B7a, B8); the free-space estimate (step 2
of a run); the open shot's document only in apply settings and linear ("Frame modes", B7a).

## Open questions — answered by the architect (2026-12-20)

The user may overrule any of these; none blocks a step before the one named.
1. *The common exposure level:* the darkest frame's capture, the difference given back to the
   result ("Linear frames"; ADR 063 §2). It develops as bright as the literal reading, without
   clipping darker frames' highlights. (B4)
2. *Lenses that record no aperture:* a field no frame records is left out with a warning; one
   missing from some frames fails preflight. This is the "decide" the user left open on
   2026-12-20. (B4)
3. *The result's starting settings:* its defaults plus Exposure `E_ref + h`, the reference's base
   look and noise reduction off; nothing else is carried. (B6, B7b)
4. *Exposure in an ordinary DNG export:* baked in (linear-dng-plan.md). (D3)
5. *libtiff headers* (linear-dng-plan.md): answered. Done in 7a527a2, which added them to the
   dependency lists; the headers are present in the container (4.7.0). D0's `pkg-config` gate
   remains as a check only. (D0)
6. *Float frames:* float stays the presets' default: Hugin treats float as linear and enblend, by
   its help, blends float in identity space; 16-bit is the B11 fallback. Measured 2026-12-20:
   enblend and enfuse 4.2 mix float frames in log(1 + v) even in identity space, so float blends
   are only approximately linear (6 % halfway between 0.12 and 0.61); the user accepted this and
   float stays the default (ADR 063 section 4; B11 tests it). (B1)
7. *D4:* parked unless asked.

## Open questions

1. *A result Arraw cannot read* (review of B7a, 2026-12-22). A tool may write a result in a
   format Arraw cannot import (for example `.exr`). The run places it
   and warns that it has no sidecar and so no provenance. Options: (a) accept this; (b) write the
   sidecar from the path alone (provenance and no pixel metadata); (c) have `validateTool` refuse
   result extensions Arraw cannot import. Behaviour stays (a) until the user decides. (B7a, B1)

## Open items (review of B5, 2026-12-22)

1. *Windows: end the whole process tree on cancel* (Job object with
   `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`, assigned before the process resumes); until then, deleting
   the working folder after a cancel must tolerate failure and report what was left. B7a, which
   deletes the working folder, handles a failed deletion: the run still reports the cancel, and
   names the folder and what was left in it as a warning. On POSIX, B5 runs each step in its own
   process group and ends the whole group on cancel.
2. *Ctrl+C in the CLI.* A step leads its own process group, so the terminal's SIGINT no longer
   reaches it. B8 turns SIGINT into a cancel, so that the step and its children end with the CLI.
