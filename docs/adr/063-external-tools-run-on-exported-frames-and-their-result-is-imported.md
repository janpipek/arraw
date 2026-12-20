# External tools run on exported frames and their result is imported

Status: proposed, 2026-12-19, branch `external-tools`. The plan is
[external-tools-hook-plan.md](../ideas/external-tools-hook-plan.md) (steps B0 to B11), the first
step of [external-tools-plan.md](../ideas/external-tools-plan.md). It is built on the export
batch and the renderer of [ADR 062](062-exports-go-through-one-renderer-and-one-export-batch-in-the-library.md).
The answers of the user to the plan's open questions (2026-12-19) are part of this decision.

`docs/desired-features.md` ("What it is not") says Arraw does not do panoramas, HDR merging or
layered compositing, and the engine keeps that stance. The photographer still wants a panorama
and a focus stack from a set of shots. Mature tools do the compositing (Hugin, `enblend`,
`enfuse`, `align_image_stack`, commercial stackers). What Arraw can do better than they can is
hand them frames that are already developed well, with the lens corrected and the exposure and
white balance matched, and take the result back into the folder.

## Decision

The hook is a library feature first, then a CLI command and an app menu. It exports the frames,
runs an external tool as a subprocess and imports the result. Compositing stays outside the
engine.

| Question | Decision |
|---|---|
| Hook | Export the frames, run the tool as a subprocess, import the result. Library first, then the CLI (`tool list`, `tool show NAME`, `tool run NAME FILES…`) and the app (**Merge ▸**). |
| Frames | 16-bit TIFF, Adobe RGB (the widest output `exportImage` has), capture metadata carried. |
| Frame recipe | Section 2. |
| Frame base look | The `linear` base look ([ADR 060](060-a-base-look-is-a-gain-and-a-curve-under-the-tone-controls.md)), so no tone curve is baked into the frames. |
| Templates | An argument vector with no shell, with placeholders (section 1). |
| Built-in tools | Hugin panorama and `align_image_stack` + `enfuse` focus stack, defined in code. Others are custom. |
| Storage | `external-tools.json` in `configDirectory()`, versioned as in ADR 051 and 054, holding custom tools, optional `searchPaths` per platform and an optional working-folder root. |
| Working folder | In the system temporary location (section 3). |
| Result | Beside the first source, numbered and never replacing (section 4). |
| Provenance | `xmpMM:Ingredients` and `arraw:derivedBy` in the result's sidecar (section 5). |
| Subprocess | `QProcess` in core, behind a private header, no shell (section 6). |
| Devices | A run makes its `Renderer` for the export phase only (section 7). |

### 1. Templates: an argument vector and its placeholders

A tool is a name, a kind (`Panorama`, `FocusStack`, `Custom`), a result suffix and a list of
steps, and a step is an argument vector: the first argument is the program, the rest are its
arguments. **No shell is involved**, so nothing is quoted, globbed, piped or expanded by anyone
but Arraw. A longer pipeline goes into a script the user writes and a one-step tool that runs it.

Placeholders:
- `{inputs}`: every frame, as one argument each, in order.
- `{output}`: the tool's result, a path in the working folder.
- `{workdir}`: the working folder.
- `{first}`: the first frame.
- `{files:PATTERN}`: when its step starts, the files in the working folder that match a pattern
  with `*`, sorted. It replaces a shell glob for intermediate series such as `remapped*.tif` and
  `aligned_*.tif`. The pattern names files, not folders.

Grammar rules:
- A **list placeholder** (`{inputs}`, `{files:…}`) must be a whole argument, since it becomes
  several. A **scalar placeholder** (`{output}`, `{workdir}`, `{first}`) may sit inside an
  argument (`{workdir}/project.pto`).
- An unknown placeholder, a step without a program, a tool without `{output}` in any step, and a
  suffix that is not a safe file-name part make a tool invalid. A tool that fails to validate in
  the file is unusable and is kept verbatim, as an unusable export preset is.
- **Arguments are UTF-8 `std::string`s.** Paths enter an argument through `u8string()`, never
  `.string()`, and reach `QProcess` through `QString::fromUtf8`, so non-ASCII file names survive
  on Windows, where the narrow encoding is a code page.
- On Windows a `.bat` or `.cmd` script cannot be started without a shell. A custom tool runs it as
  `cmd /c script.bat …`. Nothing else uses `cmd`.
- A program is resolved with `QStandardPaths::findExecutable` over the tool's search paths, then
  `PATH`. A tool whose programs are missing is listed as such and cannot run.

The built-in templates are tuned against the real tools in B11:
- Hugin panorama (`hugin-panorama`, suffix `-pano`): `pto_gen`, `cpfind --multirow`, `cpclean`,
  `autooptimiser -p -l -s` (positions, level, size: no lens or photometric optimisation, since
  Arraw has corrected the lens and matched the exposure), `pano_modify --canvas=AUTO
  --crop=AUTO`, `nona -m TIFF_m`, `enblend -o {output} {files:remapped*.tif}`.
- Focus stack (`enfuse-focus-stack`, suffix `-stack`): `align_image_stack -m -a
  {workdir}/aligned_ {inputs}`, then `enfuse` with contrast weight only, `--hard-mask`, over
  `{files:aligned_*.tif}`.

### 2. The frame recipe

Each frame is the shot developed by `toolFrame(frame, reference)`, the reference being the shot
that is open, or the first:
1. The frame's state is reset to the defaults of its kind, so tone, colour, geometry, spots and
   masks are neutral, and its base look is `linear`.
2. The frame keeps **its own lens corrections, noise reduction and demosaic**, carried by
   `withCopiedSettings` over `copiedSettingsOf(frame)`.
3. White balance and exposure are **the reference's**, so that seams and stack slices match. An
   As Shot white balance on the reference becomes Custom at the reference's own as-shot
   temperature and tint (`asShotTemperature`), so that every frame gets the same light and not
   its own reading. Between a RAW and a non-RAW frame the white balance is skipped, as
   `withCopiedSettings` reports (ADR 008).
4. Frames are written as 16-bit Adobe RGB TIFFs with the capture metadata, which `pto_gen` needs
   for the field of view. Many RAWs lack `FocalLengthIn35mmFilm`, so frames get it written when
   Arraw knows it from the lens facts and the source has none. Location and descriptive metadata
   are not carried.

Frames go through `runExportBatch` as items with no document and the edit above, an explicit
destination `frame-NNN.tif` in the working folder, and `CollisionPolicy::Refuse`. Whatever the
batch rules say about unreadable sidecars (ADR 062: it fails the file, in every front end)
applies to frames.

### 3. The working folder

The run works in a fresh folder in the **system temporary location**
(`std::filesystem::temp_directory_path()`, `QStandardPaths::TempLocation`), or in the `workRoot`
of the tools file when it sets one. Before any frame is written the free space is checked against
the expected size of the frames (width times height times 6 bytes per frame, with a margin for the
intermediate files), and a short disk fails the run early with a message that says how much is
needed and where. The folder is **deleted when the run succeeds** and **kept when it fails**,
its path given with the tool's log; `--keep-workdir` keeps it on success as well.

This trades the property of the first draft (a hidden folder beside the first source, the same
file system as the result) for a clean source folder: no dot folder appears, nothing is watched
that should not be, and a crash leaves the sources' folder alone. The cost is that the result is
moved across file systems (section 4), and that a small `/tmp` on a tmpfs can be too small. The
free-space check and `workRoot` are the answer to the second.

### 4. The result

The tool's `{output}` must exist when the last step ends, or the run fails. It is moved to
`<folder of the first source>/<stem><suffix>.tif` (`-pano` and `-stack` for the built-ins,
`-<slug of the tool name>` for a custom tool), imported with default settings. "Imported" means
placed in the folder: Arraw has no catalogue, so the film strip lists the file.

The name is chosen by `uniquePath`, the one numbering style of ADR 062: an existing name gets
`_2`, `_3`, and so on, so the first result is `IMG_1234-pano.tif` and the next `IMG_1234-pano_2.tif`.
The move **never replaces** a file: it uses `QFile::rename`, which refuses an existing target
(and copies and removes across file systems), and when the name was taken between choosing it and
moving, the run retries with the next free number. A result's stem never pairs it with a source
(`groupShots`), and the sources are never touched.

### 5. Provenance

The result's sidecar records where it came from:
- `xmpMM:Ingredients`, an `rdf:Bag` of `stRef:filePath`, relative to the result with generic `/`
  separators. It is the standard field other asset managers read.
- `arraw:derivedBy`, the tool's name.

They are optional keys whose absence means "not derived", so the sidecar version does not change
(ADR 051's rule). `writeSidecarProvenance` takes the sibling lock and patches its own keys,
keeping everything else, and a later develop or marks write keeps them.

### 6. The subprocess

- `QProcess` in core, behind a private header (`ToolProcess`), so no `QProcess` reaches
  `include/`. Core already links Qt Core.
- Program and arguments are converted with `QString::fromUtf8`. The working directory is the
  working folder, the environment is inherited. There is no shell.
- stdout and stderr are merged and appended to `<workdir>/tool.log`, with a header line per step.
  The end of the log is reported with a failure.
- A non-zero exit, a crash, or a program that cannot be started fails the run, names the step
  and keeps the working folder.
- **Cancelling** terminates the process and, after 2 s, kills it. A run cancelled leaves no
  result. The same applies when the owner of a worker is destroyed.
- **There is no timeout** by default: a stitch of a large series can take an hour.
- A run never throws, except `std::invalid_argument` for a job with fewer than two frames or an
  invalid tool.

### 7. Devices: a per-phase `Renderer`

A run builds its `Renderer` from the job's policy and factory for the **export phase only** and
destroys it before the first tool step. The app therefore holds a third GPU device (besides the
preview's and the export queue's) only while frames are exported, and the tools get the VRAM.
Progress has three phases: exporting (per frame), running (per step) and importing.

### 8. Fronts

- **Library:** `include/ExternalTools.h` (tools, templates, the store) and
  `include/ExternalToolRun.h` (the frame recipe and `runExternalTool`).
- **CLI:** `arraw-cli tool list | show NAME | run NAME FILES…`, with `--reference FILE`,
  `--keep-workdir` and the device options of `export`. `run` prints the result's path on stdout.
  An unknown tool or missing programs are a usage error (exit 2), a failed run exits 1.
- **App:** **Merge ▸** in the film strip's context menu and in the File menu, enabled for two or
  more selected shots, a tool with missing programs disabled with a tooltip naming them. The
  status line shows progress with Cancel. On success the film strip selects the result, on failure
  a dialog offers **Show Log**. Custom tools are edited in a dialog (B10b) that lists the
  built-ins read-only, adds, edits, duplicates and removes custom tools, and checks that each
  program can be found; it writes through `ExternalToolStore`. **Edit Tools File…** stays as a
  secondary action.
- **Tests:** a small compiled helper, `arraw-fake-tool`, so the unit tests run on Windows too.
  Real-tool cases skip when the programs are missing, and Linux CI installs `hugin-tools`,
  `enblend` and `enfuse`.

## Alternatives considered

- **OpenCV `cv::Stitcher`.** One dependency would give panoramas without a subprocess. Rejected:
  it is a large dependency for one feature, its stitching quality and control are below Hugin's
  and `enblend`'s, it does nothing for focus stacking, and it would put compositing inside the
  engine, against the stance of `desired-features.md`.
- **An in-engine stitcher or stacker.** Full control and no external programs. Rejected: it is a
  project of its own (control points, optimisation, projections, seam finding, blending), the
  existing tools do it better, and the user decided compositing stays outside.
- **Running the template through a shell.** Globs, pipes and `&&` would make long pipelines
  easy to write. Rejected: quoting differs between `sh` and `cmd`, file names with spaces or
  non-ASCII characters become an injection and portability problem, and Windows has no `sh`.
  Placeholders that expand to separate arguments, `{files:PATTERN}` and a script for the rest
  cover the need.
- **A hidden working folder beside the first source.** Same file system as the result and the
  film strip does not list dot folders. Superseded by the user's decision for the system
  temporary location (section 3), with a free-space check.
- **Provenance in a private key only.** Simpler, but invisible to other tools. `xmpMM:Ingredients`
  is standard, so it is used and `arraw:derivedBy` is added for the tool.
- **Frames at the default Standard base look.** Rejected: a tone curve baked into frames shows in
  the seams and in the result, which is then developed again. `linear` leaves the tone for the
  result.

## Consequences

- Arraw gains panoramas and focus stacks without any compositing code, and the user can add any
  tool that takes files and writes a file.
- The tools run on 16-bit Adobe RGB TIFFs, not on linear camera data, and the result is a TIFF
  that Arraw opens like any other (an embedded ICC profile is converted into the working space).
  Linear camera-space export, linear DNG and the presets on linear data are later steps.
- A panorama's transparent borders (alpha) arrive as they are, and cropping is the user's job.
- Frames can total gigabytes in the temporary location. The check fails early, and the folder is
  deleted on success only; a failed run leaves it for the user to read the log and delete.
- The real tools are installed in the development container and on Linux CI
  (`tools/ci/install-deps.sh`), so B11 (tuning the templates) can run in either. An old `enfuse`
  that spells an option differently needs a custom tool.
- Results join the folder as ordinary files. Nothing links them back to the sources except the
  sidecar's provenance.
- Two more places hold a Renderer's device at times (the export phase of a run and the export
  queue), and nothing holds one while a tool runs.
- Out of scope, and reusable later: Python, focus peaking, the "Edit in…" round trip, which can
  take the templates, program detection and result handling as they are.
