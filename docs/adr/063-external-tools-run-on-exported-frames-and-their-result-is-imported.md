# External tools run on exported frames and their result is imported

Status: accepted by the user, 2026-12-23 (the real-tool tests of step B11 pass locally; the workflow runs them
on Linux with `ARRAW_REQUIRE_MERGE_TOOLS=1`, but no CI run has happened yet), branch
`external-tools`; proposed 2026-12-19; **revised 2026-12-20** for the user's decisions of that day
(frame modes, the linear round trip first, capture-exposure matching, a linear DNG result) and the
first review round
(`docs/reviews/claude-opus-5-5_2026-12-19_external-tools-hook-implementation.md`); the second round
(`docs/reviews/claude-opus-5-5_2026-12-20_linear-dng-plan.md`) is resolved in
[linear-dng-plan.md](../ideas/linear-dng-plan.md), "Review resolution". The plan is
[external-tools-hook-plan.md](../ideas/external-tools-hook-plan.md), steps 1 and 4 of
[external-tools-plan.md](../ideas/external-tools-plan.md). It is built on the export batch and the
renderer of [ADR 062](062-exports-go-through-one-renderer-and-one-export-batch-in-the-library.md)
and on the linear render, linear TIFF and linear DNG of [ADR
064](064-linear-exports-stay-in-camera-space-and-a-linear-dng-reads-back-as-a-raw.md). The user's
answers of 2026-12-19 and 2026-12-20 are part of this decision.

`docs/desired-features.md` ("What it is not") says Arraw does not do panoramas, HDR merging or
layered compositing, and the engine keeps that stance. The photographer still wants a panorama
and a focus stack from a set of shots. Mature tools do the compositing (Hugin, `enblend`,
`enfuse`, `align_image_stack`, commercial stackers). What Arraw can do better than they can is
hand them frames that are prepared well, with the lens corrected and the exposure and white
balance matched, and take the result back in a form that is still a raw: Lightroom's model, where
frames are merged before any profile or look.

## Decision

The hook is a library feature first, then a CLI command and an app menu. It hands frames to an
external tool, runs the tool as a subprocess and imports the result. Compositing stays outside the
engine.

| Question | Decision |
|---|---|
| Hook | Hand over the frames, run the tool as a subprocess, import the result. Library first, then the CLI (`tool list`, `tool show NAME`, `tool run NAME FILES…`) and the app (**Merge ▸**). |
| Frame modes | Four (section 1): **original**, **ignore settings**, **apply settings**, **linear**. Each tool declares its default and the modes it accepts; a run may pick another accepted mode. |
| Built-in tools | Hugin panorama and `align_image_stack` + `enfuse` focus stack, defined in code, linear only. Others are custom. |
| Linear frames | Camera-space linear TIFF (ADR 064), each shot's lens corrections, noise reduction and demosaic, the reference's white balance, exposure matched by capture EV (section 2). |
| Result | Follows the mode: a linear DNG from linear frames, opened like a raw (section 3); otherwise what the tool writes, imported as it is. |
| Templates | An argument vector with no shell, with placeholders (section 4). |
| Storage | `external-tools.json` in `configDirectory()`, versioned as in ADR 051 and 054: custom tools, optional `searchPaths` per platform, optional working-folder root. |
| Working folder | In the system temporary location, with a best-effort free-space check (section 5). |
| Placing the result | Beside the first source, under a stem no file has, never replacing (section 6). |
| Provenance | `xmpMM:Ingredients` and `arraw:derivedBy` in the result's sidecar, written fresh (section 7). |
| Subprocess | `QProcess` in core, behind a private header, no shell; `cmd` arguments checked on Windows (section 8). |
| Devices | A run makes its `Renderer` for handing over frames only (section 9). |

### 1. Frame modes

- **original:** each shot's primary file, copied unchanged into the working folder. Copies keep
  the sources out of the tool's reach and give it short relative names.
- **ignore settings:** 16-bit Adobe RGB TIFF of each shot's default state: no sidecar read, so a
  RAW gets `defaultStateFor` (the default base look and colour noise reduction) and the default
  negative, and a JPEG, PNG or TIFF the identity. The open shot's document is not used either, so
  its unsaved edits do not leak in; the same holds for original.
- **apply settings:** 16-bit Adobe RGB TIFF of each shot as arraw shows it: its active state (no
  snapshot switched to). In the app the open shot goes with its unsaved edits, as the single-photo
  export does; the others as saved. This is the frame side of "Edit in…" (`parked-ideas.md`).
- **linear:** section 2.

Every rendered mode exports through `runExportBatch` with `snapshot` none, `filter` all (a
rejected frame is still a frame), the capture group of metadata only, an explicit destination
`frame-NNN.<ext>` in the working folder and `CollisionPolicy::Refuse`. Exports write no sidecars.
An unreadable sidecar fails the file and so the run, as ADR 062 rules for every export; in ignore
settings no sidecar is read. Built-in kinds take two frames or more; a custom tool one or more; a
frame given twice is refused.

### 2. Linear frames

Preflight, before anything is written, fails with the frames and the reason when a frame is not a
RAW, when the frames come from cameras with different colour (one DNG holds one matrix), when a
frame lacks ExposureTime, FNumber or ISO that other frames record, when the frames' capture
brightness spans more than the Exposure range (5 EV), or, for a focus stack, when sizes differ. A
field that **no** frame records (an adapted manual lens writes no FNumber) is left out of every
frame's brightness, with a warning that it is assumed equal: arraw cannot know it differs, and
refusing would make the built-in focus stack unusable with manual macro lenses.

Exposure: a frame's capture brightness is `B = log2(t × ISO / N²)`. Frame `i` gets Exposure
`B_min − B_i` EV (a gain of at most 1), so every frame sits at the darkest frame's capture and no
highlight any frame recorded is lifted past white, which arraw's 16-bit decode would clip.
Relative to the reference each frame is corrected by its capture EV difference, as decided. The
headroom `h = B_ref − B_min` and the reference's own Exposure `E_ref` go to the result (section
3). With equal exposures `h` is 0.

Blown pixels: the linear render neutralises them toward their largest channel (ADR 064 §2), so
frames whose as-shot white balance differs from the reference's bring no cast into the merge.

White balance: the reference's on every frame, an As Shot reference resolved to Custom at its own
as-shot temperature and tint, so all frames get one set of camera-channel gains.

Per frame: everything is reset but the frame's own noise reduction, lens corrections and
demosaic; rendered linear (ADR 064), with no crop, rotation, spots, masks, tone, colour or look.
The capture metadata is carried with two overrides: the 35 mm focal length where the source has
none (for `pto_gen`'s field of view), and the darkest frame's ExposureTime, FNumber and ISO, since
every frame now has that exposure; otherwise `pto_gen` would read the original exposures and
`nona` would correct the frames twice.

### 3. The linear result

The tool writes a TIFF in the working folder. Arraw reads it as camera values in the reference's
linear encoding and writes a linear DNG (ADR 064) with the reference's colour matrix, the common
white balance as `AsShotNeutral`, the reference's EXIF except the exposure triple, which is the
darkest frame's (the exposure the pixels have, so a result used as a frame of a later merge is
matched correctly), and `BaselineExposure = E_ref + h`. Arraw
opens it as a raw, so white balance, exposure, highlight latitude and the base look apply to the
whole result. Its sidecar starts from the DNG's default state with Exposure `E_ref + h`, the
reference's base look, and noise reduction off (the frames had theirs). Transparent borders
become black: LinearRaw has no alpha.

### 4. Templates: an argument vector and its placeholders

A tool is a name, a kind (`Panorama`, `FocusStack`, `Custom`), a result suffix, a result
extension, a default mode and the accepted modes, a linear depth (16 or 32 bits) and a list of
steps. A step is an argument vector: the program, then its arguments. **No shell** is involved
(except `cmd` on Windows, section 8). A longer pipeline goes into a script the user writes.

Placeholders:
- `{inputs}`: every frame, one argument each, in order, **relative to the working folder**, which
  is the current directory of every step;
- `{first}`: the first frame, relative;
- `{output}`: the tool's result, relative: `result.tif` in linear mode, `result.<extension>`
  otherwise;
- `{workdir}`: the working folder, absolute;
- `{files:PATTERN}`: when its step starts, the files of the working folder that match a `*`
  pattern, sorted, relative; no match fails the step, naming the pattern;
- `{{` and `}}`: literal braces.

A list placeholder must be a whole argument; a scalar one may sit inside an argument. An unknown
placeholder, a lone brace, a step without a program, no `{output}`, an unsafe suffix or extension,
or modes that do not fit make a tool invalid; an invalid tool in the file is unusable and kept
verbatim. The stored suffix wins; the dialog proposes `-<slug of the name>`. Arguments are UTF-8:
paths enter through `u8string()` and reach `QProcess` through `QString::fromUtf8`. A program is
resolved with `QStandardPaths::findExecutable` over the tool's search paths, then `PATH`.

The built-in templates (tuned in B11):
- Hugin panorama (`-pano`): `pto_gen`, `cpfind --multirow`, `cpclean`, `autooptimiser -p -l -s`
  (no lens or photometric optimisation: the frames are corrected and matched), `pano_modify
  --canvas=AUTO --crop=AUTO`, `nona -r hdr -m TIFF_m` (HDR output: float layers, and no response
  curve for float frames), `enblend --blend-colorspace=identity`.
- Focus stack (`-stack`): `align_image_stack -l -m`, then `enfuse --blend-colorspace=identity`
  with contrast weight only, `--contrast-edge-scale=0.3` and `--hard-mask`.

Identity blend space makes 16-bit blending linear. By their help, enblend and enfuse 4.2 already
default to it for float images and for images without an ICC profile, which Arraw's linear frames
are; the option states it explicitly, so the result does not depend on that default. Float frames
are different: enblend and enfuse 4.2 mix them in log(1 + v) even in identity space (measured
2026-12-20), so a float blend is only approximately linear. Equal values are kept, and the error
grows with the difference between the frames (6 % halfway between 0.12 and 0.61). Float stays the
presets' default because Hugin is understood to treat it as linear and it avoids quantisation.
`--hard-mask` does not make a blend linear, as coarser pyramid levels still mix frames.
`nona -r hdr` keeps the values of float frames and writes float layers (measured 2026-12-20); it
applies a response curve to 16-bit frames, so a 16-bit fallback leaves the option out. The real-tool
tests (`[tools][real]`, step B11) confirm `nona -r hdr`, the identity blend space and the float
log(1 + v) mixing above, and run both presets on synthetic frames. They check that
`align_image_stack -l -m` keeps linear values; the values are the same with or without `-l`, so
the test does not show what `-l` itself does.
Contrast weighting was measured on a synthetic focus stack whose out-of-focus bands are a Gaussian
blur of the sharp texture (sigma 2.5 pixels one band away, 5 pixels two bands away). The measure is
the energy of the 3x3 Laplacian inside a band, relative to the same band in its sharp frame: the
blurred frames keep about 0.5 % of it, and the result keeps 103 %, 99 % and 85 % in the top,
middle and bottom band. Enfuse's default contrast window gives 100 %, 96 % and 82 %, and
`--contrast-edge-scale=0.3` (in the template) adds 2 to 4 points. The test requires 0.81 of the
sharp frame's energy: that is 90 % for an even mix (w²), and under `--hard-mask`, where energy
follows the share of pixels taken from the sharp frame, about 81 % of the pixels. The bottom band
is the weakest, and the cause was looked for by running the stack by hand on the exported frames
(top, middle, bottom band: 1.030, 1.009, 0.874): with `--gray-projector=l-star` the numbers are
the same, and on gamma-encoded frames (v^(1/2.2)) they are 1.029, 1.001 and 0.847, so linear
data is not the cause (the image edge in the pyramid or the resampling by `align_image_stack -m`
remain candidates). An earlier measure (98 % against 83 % of the pixels nearest to the sharp
frame) used out-of-focus frames that only lacked the finest octaves of the texture and is not
comparable. The tests need the programs: they skip without them, and fail on Linux CI
(`ARRAW_REQUIRE_MERGE_TOOLS=1`).

### 5. The working folder

A fresh folder in the **system temporary location**, or in the tools file's `workRoot`. Before any
frame is handed over, the free space is checked: the frames' estimated bytes (width × height
after orientation × 6 for 16-bit RGB or 12 for float, plus 2 or 4 when the source has transparency,
or the files' sizes in original mode) times 4 for a panorama, 3 for a focus stack, 2 for a custom
tool, and the destination folder for the expected result. The check is best effort; a shortage fails the run early, saying how much is needed and where. The folder is
**deleted on success and on cancel** unless `--keep-workdir` is given, and **always kept on
failure** with its path given with the tool's log.

### 6. Placing the result

The tool's `{output}` must exist when the last step ends, or the run fails. The result goes beside
the first source as `<stem><suffix>.dng` (linear) or `<stem><suffix>.<extension>`, under the first
of `<stem><suffix>`, `…_2`, `…_3` whose **stem no entry of the folder has**, case-insensitively,
sidecars included. A stale sidecar therefore cannot attach to a new result, and an older result of
another format cannot become a companion of the new one (`groupShots`).

The move **never replaces** a file and is Arraw's own: across file systems the result is copied to
a hidden name in the destination folder first; then a no-replace rename (`MoveFileExW` without
replacement on Windows, `link` and `unlink` on POSIX, or an exclusively created placeholder where
links are unsupported). A name taken meanwhile gives the next number. The sources are never
touched.

### 7. Provenance

The result's sidecar records `xmpMM:Ingredients`, an `rdf:Bag` of `stRef:filePath` relative to
the result with `/` separators (the standard field other asset managers read), and
`arraw:derivedBy`, the tool's name. They are optional keys whose absence means "not derived", so
the sidecar version does not change (ADR 051). The sidecar is written fresh, under the sibling
lock, and never over one that exists; later develop and marks writes keep the keys.

### 8. The subprocess

- `QProcess` in core behind a private header (`ToolProcess`); core already links Qt Core.
- The working directory is the working folder; the environment is inherited.
- stdout and stderr go to `<workdir>/tool.log`, a header line per step; the end of the log is
  reported with a failure.
- A non-zero exit, a crash, or a program that cannot be started fails the run, names the step and
  keeps the working folder.
- **Cancelling** terminates the process and kills it after 2 s; no result is left and the working
  folder is deleted unless `--keep-workdir` was given. The same applies when the owner of a worker
  is destroyed.
- **No timeout** by default: a large stitch can take an hour.
- **Windows:** a `cmd.exe`, `.bat` or `.cmd` program (which `CreateProcess` starts through `cmd`
  in any case) runs as `cmd /d /s /c`, and a step whose expanded arguments hold `%`, `^`, `&`, `|`,
  `<`, `>`, `"`, `!` or a line break is refused before it starts, naming the argument. Relative
  frame names keep Arraw's own arguments clear of them.
- A run never throws, except `std::invalid_argument` for an invalid tool, a mode the tool does not
  accept, too few frames, or a frame given twice.

### 9. Devices: a per-phase `Renderer`

A run builds its `Renderer` from the job's policy and factory for handing over frames only and
destroys it before the first tool step. The app therefore holds a third GPU device (besides the
preview's and the export queue's) only while frames are rendered, and the tools get the VRAM.
Progress has three phases: handing over (per frame), running (per step) and importing.

### 10. Fronts

- **Library:** `include/ExternalTools.h` (modes, tools, templates, the store) and
  `include/ExternalToolRun.h` (capture exposure, preflight, frame recipes, `runExternalTool`).
- **CLI:** `arraw-cli tool list | show NAME | run NAME FILES…`, with `--mode`, `--reference`,
  `--keep-workdir` and the device options of `export`. `run` prints the result's path on stdout.
  An unknown tool, missing programs, a mode the tool does not accept, too few inputs or an input
  given twice are a usage error (exit 2); a failed run, preflight included, exits 1.
- **App:** **Merge ▸** in the film strip's context menu and the File menu, enabled for enough
  selected shots, a tool with missing programs disabled with a tooltip naming them; a run dialog
  when the tool accepts several modes; progress with Cancel; on success the film strip selects the
  result, on failure **Show Log**. Custom tools are edited in a dialog that lists the built-ins
  read-only, adds, edits, duplicates and removes custom tools and checks their programs, writing
  through `ExternalToolStore`; **Edit Tools File…** is a secondary action.
- **Tests:** a compiled helper, `arraw-fake-tool`, so the unit tests run on Windows. Real-tool
  cases skip when the programs are missing and fail instead under `ARRAW_REQUIRE_MERGE_TOOLS=1`,
  which Linux CI sets; CI installs `hugin-tools`, `enblend` and `enfuse`.

## Alternatives considered

- **OpenCV `cv::Stitcher`.** One dependency, no subprocess. Rejected: large for one feature, below
  Hugin's and `enblend`'s quality and control, nothing for focus stacking, and compositing inside
  the engine.
- **An in-engine stitcher or stacker.** Rejected: a project of its own, done better by the tools,
  and against the user's decision.
- **Running the template through a shell.** Rejected: quoting differs between `sh` and `cmd`, file
  names with spaces or non-ASCII characters become an injection and portability problem, and
  Windows has no `sh`. Placeholders, `{files:PATTERN}` and a script cover the need.
- **The hook first, on 16-bit Adobe RGB frames with the `linear` base look.** The 2026-12-19 order.
  Withdrawn by the user: the result would be a TIFF developed a second time, the look's baseline
  would have to be carried by hand, and seams of auto-exposed series would show. Frames in an
  output space remain available as the apply-settings and ignore-settings modes.
- **Copying the reference's Exposure slider to every frame.** Matches only when every shot had the
  same camera exposure. Replaced by capture-EV matching.
- **Matching at the reference's capture rather than the darkest frame's.** Literal, but it lifts
  darker frames past white, and arraw's 16-bit decode of the result clips them. Rejected by the
  architect (2026-12-20): the darkest level develops as bright and loses nothing.
- **The reference's exposure triple in the result's EXIF.** What the photographer remembers, but
  it contradicts the pixels by `h` and mismatches a result used as a frame of another merge.
- **Failing frames when no frame records a field.** Strict, but it rules out manual lenses, whose
  frames all lack FNumber, for no gain in matching.
- **Blending blown pixels toward white in the linear frames.** Keeps them white after the merge,
  but at the common level it lifts a bright frame's top stop up to 5 EV above the darker frames'
  data, which shows as seams. Neutralising them (no cast, level kept) was chosen.
- **Telling the tool about frames without capture metadata instead of failing.** Rejected: a
  merge with unmatched frames shows seams with no warning that a photographer would read.
- **A hidden working folder beside the first source.** Superseded by the user's decision for the
  system temporary location.
- **Provenance in a private key only.** Invisible to other tools; `xmpMM:Ingredients` is standard.
- **Passing the sources' own paths in original mode.** Saves a copy, but a tool could write beside
  or over the sources, and long or non-ASCII paths reach tools with weak Unicode handling.

## Consequences

- Arraw gains panoramas and focus stacks without compositing code, and the user can add any tool
  that takes files and writes a file, in any of the four modes.
- The built-in merges return a linear DNG that develops like the reference raw, with highlight
  latitude and the base look applied once, to the result. They need RAW frames from one camera,
  with capture exposure recorded (a field no frame records is assumed equal, with a warning).
- The result is 16-bit at the darkest frame's level: regions from the brightest frames keep
  `16 − h` bits (11 at the 5 EV limit), about a 12-bit raw pushed 5 stops. A float DNG is the
  later remedy.
- A blown area from a frame brighter than the darkest sits below white in the result and develops
  light grey without a cast, not white (the ADR 061 clip signal cannot find it), wherever no
  darker frame covers it. Blown areas of the darkest frame stay white.
- Linear frames in float take 12 bytes per pixel in the temporary location (a 30-frame panorama of
  24 MP is 8.6 GB before intermediates). The check fails early, and `workRoot` moves the folder. On
  many Linux systems `/tmp` is a RAM-backed tmpfs, or is cleaned at boot or by `systemd-tmpfiles`,
  so a folder kept after a failure may not survive a reboot; `workRoot` is the fix there too.
- Whether `enfuse` ranks contrast well on linear data and whether Hugin keeps float data linear
  are verified by real-tool tests on CI; the plan names the fallbacks.
- Panorama borders arrive black in the DNG; cropping is the user's job.
- Results join the folder as ordinary files. Only the sidecar's provenance links them back.
- Two places hold a Renderer's device at times besides the preview: the export queue (ADR 062) and
  a run while it hands over frames. Nothing holds one while a tool runs.
- Out of scope, and reusable later: Python, focus peaking, and the "Edit in…" round trip with a
  watched file, which can take the templates, the apply-settings mode, program detection and result
  handling as they are.
