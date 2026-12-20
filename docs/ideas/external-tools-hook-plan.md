# The external-tool hook, with 16-bit TIFF (external tools step 1) — plan

Status: proposed, 2026-12-19, branch `external-tools`. This is the detailed plan of step 1 of
[external-tools-plan.md](external-tools-plan.md), whose decision table it follows. It is built on
the shared export layer of [export-batch-plan.md](export-batch-plan.md) (steps A1 to A14), so its
steps, B0 to B11, come after those, except B1 to B6 (and B4b), which depend on no A step and may
run earlier or in parallel. Revised 2026-12-19 after the review
(`docs/reviews/claude-opus-5-5_2026-12-19_export-batch-plan.md`); the decisions on its findings
are in the export batch plan's "Review resolution". The decision record will be ADR 063 (drafted in B0).

Out of scope: linear camera-space export, linear DNG and the presets on linear data (steps 2 to 4
of the proposal), Python, focus peaking, and the "Edit in…" round trip. The template, tool
detection and result-handling code is written so that "Edit in…" can reuse it later.

## Decisions

The rows marked "user" come from the proposal (2026-12-19). The rest are *(proposed)* and are
open to the questions at the end.

| Question | Answer |
|---|---|
| Hook | User. Export the frames, run the tool as a subprocess, import the result. Library first, then the CLI and the app. |
| Frames | User. 16-bit TIFF. Each frame keeps its own **lens corrections and noise reduction**, and its demosaic (negative). **White balance and exposure are the reference frame's**, the reference being the current shot. Everything else is at the defaults of its kind. *(proposed)* An As Shot white balance on the reference becomes Custom at the reference's own as-shot temperature and tint (`asShotTemperature`), so that every frame gets the same light and not its own reading. |
| Frame encoding | *(proposed)* Adobe RGB, the widest output `exportImage` has. Capture metadata is carried, because `pto_gen` needs the focal length for the field of view. Many RAWs lack `FocalLengthIn35mmFilm`, so frames get it written when Arraw knows it (B4b). Location and descriptive metadata are not. |
| Frame base look | **The `linear` base look** (user, 2026-12-19), so no tone curve is baked into the frames. |
| Devices | A run makes its `Renderer` for the export phase only and destroys it before the first tool step, so the app holds a third GPU device only while frames are exported, and the tools get the VRAM. |
| Templates | User. An argument vector with no shell. *(proposed)* Placeholders: `{inputs}` (every frame, one argument each), `{output}` (the tool's result in the working folder), `{workdir}`, `{first}`, and `{files:PATTERN}`. The last expands, when its step starts, to the files in the working folder that match a `*` pattern, sorted. This replaces a shell glob for intermediate series such as `remapped*.tif` and `aligned_*.tif`. A list placeholder must be a whole argument; a scalar placeholder may sit inside one (`{workdir}/project.pto`). Arguments are UTF-8 `std::string`s: paths enter through `u8string()` and reach `QProcess` through `QString::fromUtf8`, never `.string()`. A Windows `.bat`/`.cmd` script is run as `cmd /c script.bat …` in a custom template. |
| Built-in presets | User. Hugin panorama and `align_image_stack` + `enfuse` focus stack, defined in code. |
| Storage | User. `external-tools.json` in `configDirectory()`, versioned as in ADR 051/054. *(proposed)* It holds custom tools, an optional `searchPaths` list per platform for the executables, and an optional working-folder root. |
| Working folder | *(proposed)* A hidden `.arraw-<tool>-<random>` beside the first source: the same file system as the result (frames can total gigabytes, and `/tmp` is often a small tmpfs), and the film strip does not list dot folders (`isListedFolderName`, `Shot.cpp:159`). If that folder cannot be written, the system temporary location is used. It is deleted on success and kept on failure, its path given with the tool's log. |
| Result | User. Beside the first source, `<stem>-pano.tif` / `<stem>-stack.tif` (custom: `-<slug of the tool name>`), imported with default settings. An existing name gets `_2`, `_3`, … (`uniquePath`, the one numbering style of ADR 062), and never overwrites: the move refuses an existing target (`QFile::rename`) and retries with the next number. "Imported" means placed in the folder: Arraw has no catalogue, so the film strip lists the file. A result's stem never pairs it with a source (`groupShots`, `Shot.h:24`). |
| Provenance | User: sources recorded in the result's sidecar. *(proposed)* `xmpMM:Ingredients` (a bag of `stRef:filePath`, relative to the result), the standard field other asset managers read (parked ideas, "Standard metadata first"), plus `arraw:derivedBy` = the tool's name. No sidecar version bump: these are optional keys whose absence means "not derived" (ADR 051's rule). |
| Process | *(proposed)* `QProcess` in core, behind a private header. The program is resolved with `QStandardPaths::findExecutable` over the tool's search paths, then `PATH`. stdout and stderr go to `<workdir>/tool.log`. Cancelling terminates and, after 2 s, kills. There is no timeout by default. |
| Fake tool | *(proposed)* A small **compiled** helper, `arraw-fake-tool` (tests only), instead of a shell script, so the unit tests also run on Windows. It copies, writes, fails, sleeps or echoes, as its arguments say. |
| CLI | *(proposed)* `arraw-cli external-tool list | show NAME | path | run NAME FILES… [--reference FILE] [--keep-workdir] [--device …] [--gpu-backend …] [--allow-software] [--config-dir DIR] [--log-format …] [--quiet]`. `run` prints the result's path on stdout. |
| App | *(proposed)* **Merge ▸** in the film strip's context menu and in the File menu. It lists the tools and is enabled for two or more selected shots; a tool whose programs are missing is disabled, with a tooltip naming them. The status line shows progress with Cancel. On success the film strip refreshes and selects the result. A failure dialog offers **Show Log**. Editing custom tools in v1 is **Edit Tools File…**, which opens the JSON, as export presets' Show File does. |
| Real tools in tests | User. Small TIFFs in `tests/fixtures/external-tools/`, real-tool cases skipped when the programs are missing, and Linux CI installs `hugin-tools`, `enblend` and `enfuse`. |

## What the code does today (verified)

- No `QProcess` anywhere in `src/`. Core links Qt Core (`CMakeLists.txt:413`), so a private
  process helper there needs no new dependency.
- Export presets:
  - versioned file and store: `include/ExportPresets.h`, `src/core/ExportPresetsJson.{h,cpp}`,
    `src/core/ExportPresetStore.cpp`;
  - the store does lock, re-read, apply, `QSaveFile` in `change()` (`ExportPresetStore.cpp:83`), and
    refuses to write newer or unreadable files;
  - the fixture pattern is `tests/fixtures/config/export-presets/v1/`;
  - the CLI commands are `src/cli/ExportPresetCommand.*`.
- `ConfigDirectory.h:23` `configDirectory()`. `ARRAW_CONFIG_DIR` is set per process for the test
  suite (`tests/main.cpp`, `tests/python/conftest.py`).
- Partial edits are already library functions:
  - `copiedSettingsOf` / `withCopiedSettings(photo, …, sections)` (`include/Edits.h:515`, `:665`)
    carry `NoiseReduction`, `Lens`, `Demosaic`, `WhiteBalance` and `Exposure` by section, with
    the RAW-only rule (ADR 008);
  - As Shot copies as As Shot (`Edits.h:584`), hence the proposed resolution to Custom;
  - `defaultStateFor` (`src/core/DevelopState.cpp:13`) gives a RAW the Standard base look and its
    colour noise reduction;
  - `asShotTemperature(const CameraNative&)` is at `include/WhiteBalance.h:89`.
- TIFF import converts an embedded ICC profile into the working space
  (`src/core/ImageImport.cpp:204`–`:212`), so an Adobe RGB result from `enblend` opens with
  correct colour.
- Sidecars:
  - `SidecarContents` (`include/Sidecar.h:95`) has no provenance field;
  - `sidecarPath` (`:204`) names `IMG_1234-pano.xmp` for a lone TIFF;
  - writers take the sibling lock and patch their own fields (ADR 051, amendment of version 2).
- Film strip:
  - `FilmStrip::setActive(primary)` and `refreshFolder()` exist (`src/app/ui/FilmStrip.h`);
  - context-menu items are filled by `setExportPresetMenuFiller` (the pattern for **Merge ▸**);
  - `exportRequested(QStringList)` is connected at `MainWindow.cpp:3302`.
- `tools/ci/install-deps.sh`, the single package list for CI and the sandbox, installs
  `hugin-tools`, `enblend` and `enfuse` (since 2026-12-20), so real-tool tests run in the dev
  container once its image is rebuilt with `just sandbox-build`. They skip in an older image.

## The design in one page

```
include/ExternalTools.h     ExternalToolKind, ToolStep {argv}, ExternalTool {name, kind, steps,
                            resultSuffix, builtIn}, builtInExternalTools(), Placeholders,
                            expandStep(), validateTool(), ToolPrograms, findPrograms(tool, paths)
src/core/ExternalToolsJson  read/write of external-tools.json (private)
include/ExternalTools.h     ExternalToolCatalog, ExternalToolStore {read, load, save, remove,
                            setAside, file}
src/core/ConfigFileLock     lock, re-read, QSaveFile, extracted from ExportPresetStore (private)
include/ExternalToolRun.h   toolFrame(frame, reference), ExternalToolJob, ToolProgress,
                            ExternalToolResult, runExternalTool(job, renderer, callbacks, log,
                            cancel)
src/core/ToolProcess        runToolStep(argv, workdir, log, cancel) with QProcess (private)
include/Sidecar.h           SidecarContents::provenance, writeSidecarProvenance()
src/cli/ExternalToolCommand list | show | path | run
src/app/ExternalToolQueue   worker thread, one run at a time, with its own Renderer
src/app/ui (MainWindow, FilmStrip)  Merge ▸, progress, cancel, result, Show Log
```

A run goes like this:
1. Make the working folder.
2. Export the frames with `runExportBatch`, through a `Renderer` made from the job's policy and
   factory and destroyed when the phase ends. Each item is a source without a document, with the
   edit `toolFrame(·, reference)`, an explicit destination `frame-001.tif`, and the spec 16-bit
   TIFF, Adobe RGB, capture metadata (with the 35 mm focal length, B4b),
   `CollisionPolicy::Refuse`.
3. Run each step with expanded arguments.
4. Check that `{output}` exists.
5. Move it to `uniquePath(<folder of first source>/<stem><suffix>.tif)` with `QFile::rename`,
   which refuses an existing target (and copies across file systems); if the name was taken
   meanwhile, retry with the next free name.
6. Write the provenance sidecar.
7. Delete the working folder, unless the run failed or `keepWorkdir` is set.

Progress has three phases: exporting (per frame), running (per step) and importing.

Built-in templates (B10 tunes them against the real tools):
- **Hugin panorama** (`hugin-panorama`, suffix `-pano`):
  1. `pto_gen -o {workdir}/project.pto {inputs}`
  2. `cpfind --multirow -o {workdir}/project.pto {workdir}/project.pto`
  3. `cpclean -o {workdir}/project.pto {workdir}/project.pto`
  4. `autooptimiser -p -l -s -o {workdir}/project.pto {workdir}/project.pto` (positions, level,
     size; no lens or photometric optimisation, since Arraw has corrected the lens and vignetting
     and matched the exposure)
  5. `pano_modify --canvas=AUTO --crop=AUTO -o {workdir}/project.pto {workdir}/project.pto`
  6. `nona -m TIFF_m -o {workdir}/remapped {workdir}/project.pto`
  7. `enblend -o {output} {files:remapped*.tif}`
- **Focus stack** (`enfuse-focus-stack`, suffix `-stack`):
  1. `align_image_stack -m -a {workdir}/aligned_ {inputs}`
  2. `enfuse --exposure-weight=0 --saturation-weight=0 --contrast-weight=1 --hard-mask -o {output}
     {files:aligned_*.tif}`

## Steps

The conventions of `export-batch-plan.md` apply: the build and both suites, `just format-check`,
a review, then a commit. Each step is independently buildable.

### B0. ADR 063 (docs only)

- `docs/adr/063-external-tools-run-on-exported-frames-and-their-result-is-imported.md`, status
  proposed. It records the decision table above, the placeholder grammar, the frame recipe, the
  working folder, provenance and the subprocess rules (no shell, no timeout, log, cancel). The
  alternatives: OpenCV `cv::Stitcher`, an in-engine stitcher, running through a shell.
- `external-tools-plan.md`: point step 1 at this plan. (Done when this plan was written; B0
  re-checks it.)
- Use Opus with high effort.

### B1. Tools, templates and built-in presets (pure)

- `include/ExternalTools.h`, `src/core/ExternalTools.cpp`:
  - `ExternalToolKind {Panorama, FocusStack, Custom}`, `ToolStep {std::vector<std::string>
    argv}`, `ExternalTool {name, kind, steps, resultSuffix, builtIn}`;
  - `builtInExternalTools()`, with the two templates above;
  - `Placeholders {inputs, output, workdir}` and `expandStep(step, placeholders,
    listFiles)`. `listFiles` is a callback for `{files:…}`, so the function stays pure. Paths
    become arguments through `u8string()` (UTF-8), never `.string()`;
  - `validateTool` checks: a name, at least one step, a program in every step's first argument,
    known placeholders only, list placeholders standing alone, `{output}` used by some step, and
    a suffix that is a safe file-name part;
  - `findPrograms(tool, searchPaths)` gives, for each distinct program, its resolved path or
    "missing", through `QStandardPaths::findExecutable`.
- `Diagnostics.h`: no new notices yet.
- **Tests** (`tests/test_ExternalTools.cpp`, `[tools]`):
  - "{inputs} expands to one argument per frame, in order";
  - "A scalar placeholder may sit inside an argument; a list placeholder may not";
  - "{files:PATTERN} expands to the matching files of the working folder, sorted";
  - "An unknown placeholder, or a step without a program, is invalid";
  - "Arguments with spaces and non-ASCII characters pass through unchanged, as UTF-8";
  - "The built-in tools are valid, and each writes {output}";
  - "findPrograms finds a program in a search path before PATH, and reports a missing one".
- Size: about 450 lines.

### B2. `external-tools.json` (pure: text in, text out)

- `src/core/ExternalToolsJson.{h,cpp}` (private), mirroring `ExportPresetsJson`:
  - `externalToolsVersion = 1`, `externalToolsFileName`;
  - top level: `{"arraw": "external-tools", "version": 1, "searchPaths": {"linux": […],
    "windows": […], "macos": […]}, "workRoot": "…", "tools": [{"name", "kind", "suffix",
    "steps": [[…argv…], …]}]}`;
  - unknown keys are kept, unusable entries are kept verbatim, names are folded with
    `presetNamesEqual`, the 1 MiB limit applies, and newer files are read with a warning.
- `Diagnostics.h`: `ExternalToolUnusable`, `ExternalToolsUnreadable`, with `describe` sentences.
- Fixtures, never edited once committed: `tests/fixtures/config/external-tools/v1/complete.json`
  and `v1/minimal.json`.
- **Tests** (`tests/test_ExternalToolsJson.cpp`, `[tools][json]`):
  - "A file written and read back is the same";
  - "An unknown key is reported and kept on write";
  - "A tool with an invalid template is unusable and kept verbatim";
  - "Names that fold alike: the first is used";
  - "A newer file is read with a warning";
  - "Not JSON, the wrong topic, or over 1 MiB is unreadable";
  - `[versions]` "Every stored version of the tools file is still read".
- Size: about 500 lines.

### B3a. The config file lock, extracted (no behaviour change)

- Extract `src/core/ConfigFileLock.{h,cpp}` (private) from `ExportPresetStore.cpp`: create the
  directory, `QLockFile` with 2 s, re-read through a callback, refuse newer and unreadable files,
  `QSaveFile`. `ExportPresetStore` uses it.
- **Tests:** all of `test_ExportPresetStore.cpp` and the `[cli]` export-preset cases pass
  unchanged. No new tests.
- Size: about 250 lines, mostly moved.

### B3b. The store

- `ExternalToolStore` in `ExternalTools.h`, `src/core/ExternalToolStore.cpp`:
  - `standard()`, `file()`, `read(log)` (built-ins first, then the file's tools by folded name,
    and `searchPaths` for this platform), `load(name)`, `save(tool)`, `remove(name)`,
    `setAside()`;
  - built-ins cannot be saved over or removed; a file tool with a built-in's name is shadowed.
- **Tests:**
  - new `tests/test_ExternalToolStore.cpp` (`[tools][store]`), on `ConfigFileLock`:
    - "A missing file reads as the built-ins alone and is not created";
    - "Save creates the file; load finds the tool whatever the case";
    - "A built-in cannot be saved over or removed";
    - "A newer or unreadable file is never written";
    - "Two stores do not lose each other's saves";
    - "The search paths of this platform are read".
- Size: about 350 lines.

### B4. The frame recipe

- `include/ExternalToolRun.h` (first part), `src/core/ExternalToolRun.cpp`:
  `toolFrame(const Photo& frame, const Photo& reference) -> Photo`:
  1. `resetState` of the frame, so its tone, colour, geometry, spots and masks are the defaults
     of its kind; the base look is the `linear` one or the default, per open question 6;
  2. the frame's own `NoiseReduction`, `Lens` and `Demosaic` through `withCopiedSettings` over
     `copiedSettingsOf(frame)`;
  3. the reference's `Exposure`, and its `WhiteBalance` resolved to Custom when As Shot (RAW
     only). Between kinds, the white balance is skipped, as `withCopiedSettings` reports.
- **Tests** (`tests/test_ExternalToolRun.cpp`, `[tools][frames]`):
  - "A frame keeps its own noise reduction, lens corrections and demosaic";
  - "Every frame takes the reference's exposure";
  - "An As Shot reference gives every frame its as-shot temperature and tint as Custom";
  - "A Custom reference white balance is copied as it is";
  - "Tone, crop, spots, masks and the active snapshot are left at their defaults";
  - "A frame that is not a RAW takes the exposure and skips the white balance";
  - "A RAW frame's base look is the one open question 6 chose".
- Size: about 300 lines.

### B4b. Frames carry their 35 mm focal length

- `include/ImageExport.h`: `ExportMetadata::focalLength35mm` (`std::optional<double>`), written
  as `Exif.Photo.FocalLengthIn35mmFilm` (and its XMP twin) **only when the source has none** and
  the capture group is selected. Nothing else sets it, so ordinary exports do not change.
- `src/core/MetadataEmbedding.cpp`: the write, beside the capture table (`:58`–`:59`).
- The value comes from the photograph's lens facts (`focalLength35`, filled by
  `RawImport.cpp:293` and `LensFactsReader.cpp:185`); B7 sets it for each frame.
- **Tests** (`test_ImageExport.cpp` or the metadata suite, `[export][metadata]`):
  - "A given 35 mm focal length is written when the source has none";
  - "The source's own 35 mm focal length wins";
  - "Without the field, the metadata is unchanged".
- Size: about 150 lines.

### B5. Running a step: the process helper and the fake tool (risky: processes and cancellation)

- `src/core/ToolProcess.{h,cpp}` (private):
  - `runToolStep(argv, workdir, logFile, ProgressChannel* cancel) -> ToolStepResult {exitCode,
    crashed, cancelled, logTail}`;
  - `QProcess` with no shell, the program and arguments converted with `QString::fromUtf8`, the
    working directory, the environment inherited, and stdout and stderr merged and appended to
    `logFile` with a header line per step;
  - `waitForFinished(100)` in a loop that checks for cancellation, then `terminate()` and, after
    2 s, `kill()`;
  - a program that does not start gives a result naming it.
- `tests/support/FakeTool.cpp`: a new test executable, `arraw-fake-tool`, built in
  `tests/CMakeLists.txt`, its path passed to the suites as `ARRAW_FAKE_TOOL`. Its subcommands:
  - `copy SRC DST`;
  - `merge OUT IN…` (writes the first input to OUT and prints the inputs);
  - `fail CODE MESSAGE`;
  - `sleep SECONDS`;
  - `args` (prints each argument on a line).
- **Tests** (`tests/test_ToolProcess.cpp`, `[tools][process]`):
  - "Arguments reach the program exactly, spaces and non-ASCII included";
  - "The step runs in the working folder";
  - "stdout and stderr go to the log, a header per step";
  - "A non-zero exit is reported with the end of the log";
  - "A program that cannot be started is named";
  - "Cancelling stops a running step within a few seconds" (`[slow]`).
- Size: about 450 lines. **Risky:** process lifetime, blocking waits and cancellation from
  another thread. Use Opus.

### B6. Provenance in the result's sidecar

- `include/Sidecar.h`:
  - `Provenance {std::vector<std::filesystem::path> sources; std::string tool;}`;
  - `SidecarContents::provenance` (optional);
  - `writeSidecarProvenance(photo, const Provenance&)`, under the sibling lock, patching only
    `xmpMM:Ingredients` and `arraw:derivedBy` and keeping everything else.
- `src/core/Sidecar.cpp`:
  - reads and writes `xmpMM:Ingredients` as an `rdf:Bag` of `stRef:filePath`, with paths
    relative to the result's folder (generic `/` separators);
  - adds the `stRef` namespace;
  - does not bump the version (ADR 051: optional keys); `arraw:version` is stamped as every
    write stamps it.
- **Tests:**
  - `test_Sidecar.cpp`, `[sidecar][provenance]`:
    - "Provenance written and read back is the same";
    - "Provenance is kept by a later develop write and a marks write";
    - "Sources are stored relative to the result";
    - "A sidecar without provenance reads as none";
    - "A foreign xmpMM:Ingredients is read".
  - The frozen sidecar fixtures still read unchanged.
- Size: about 350 lines.

### B7. The run

- `include/ExternalToolRun.h` (second part):
  - `ExternalToolJob {tool, frames, reference, programs (resolved), workRoot (optional),
    keepWorkdir, devicePolicy, deviceFactory}`;
  - `ToolProgress {phase (Exporting, Running, Importing), index, count, label, fraction}`;
  - `ExternalToolResult {result, workdir (kept or empty), log, frames (ExportFileResult),
    failedStep, error, cancelled}`;
  - `runExternalTool(job, onProgress, log, cancel)`. It builds its `Renderer` from the job's
    policy and factory for the export phase and destroys it before the first step.
- It follows the sequence in "The design in one page". Any failure (a frame, a step, a missing
  `{output}`) stops the run, keeps the working folder, and says which step failed, with the log
  path. It never throws, except `std::invalid_argument` for a job with fewer than two frames or
  an invalid tool.
- **Tests** (`tests/test_ExternalToolRun.cpp`, `[tools][run]`, with `arraw-fake-tool` as a custom
  tool over fixture DNGs and PNGs):
  - "A run exports the frames, runs the steps in order and places the result beside the first
    source";
  - "The frames are 16-bit Adobe RGB TIFFs developed by the frame recipe";
  - "An existing result name gets the next free _N name, and the existing file is untouched";
  - "A result name taken between choosing and moving is not overwritten" (a seam before the
    move);
  - "A RAW-derived frame carries FocalLengthIn35mmFilm";
  - "The device is released before the first tool step" (a counting fake factory);
  - "The result's sidecar lists the sources and the tool";
  - "A failing step stops the run, keeps the working folder and names the step and the log";
  - "A missing {output} is a failure";
  - "A frame that cannot be exported fails the run before any step";
  - "Cancelling during a step stops it and leaves no result" (`[slow]`);
  - "The working folder is deleted after success unless kept";
  - "Progress goes through exporting, running and importing in order".
- Size: about 550 lines.

### B8. CLI: `external-tool`

- `src/cli/ExternalToolCommand.{h,cpp}` (new), a row in `Command.cpp`, in `arraw-cli-core`:
  - `list`: names on stdout, built-ins marked, missing programs noted on stderr;
  - `show NAME`: the tool as JSON;
  - `path`: the file;
  - `run NAME FILES…`:
    - inputs are expanded as `export` expands them, needing at least two;
    - `--reference` must be one of the inputs (default: the first);
    - device flags through `addDeviceOptions`/`parseDeviceOptions`/`policyOf` (A4), unchanged;
    - the application kind through `applicationKindFor` (A4);
    - the result's path goes on stdout, and progress and notices go through the log;
    - exit codes: 0 on success, 1 if the run failed, 2 on a usage error (also for an unknown
      tool or missing programs).
- **Tests** (`tests/test_Cli.cpp`, `[cli][tools]`, with `ARRAW_CONFIG_DIR` holding a tools file
  that defines a fake-tool tool):
  - "external-tool list shows the built-ins and the file's tools";
  - "external-tool show prints a tool as JSON that reads back";
  - "external-tool run prints the result's path and writes it beside the first input";
  - "--reference must be one of the inputs";
  - "One input is a usage error";
  - "An unknown tool, or one whose programs are missing, is a usage error naming them";
  - "A failing tool exits 1 and names the log";
  - "The top-level help lists external-tool".
- `tests/cli/ExpectExit.cmake` gets one case: an unknown tool exits 2 and loads no platform.
- Size: about 500 lines.

### B9. App: the run on a worker

- `src/app/ExternalToolQueue.{h,cpp}` (new, `arraw-app-core`):
  - one worker thread and one job at a time, with others queued;
  - each job carries the app's policy and factory (A3); `runExternalTool` makes the `Renderer` on
    the worker for the export phase only;
  - `enqueue(job) -> id`, `cancel(id)`, which cancels the running process or drops the queued
    job;
  - results and progress go to callbacks on the worker, as `ExportQueue`'s do;
  - nothing escapes the thread.
- **Tests** (`tests/test_ExternalToolQueue.cpp`, `[app][tools]`, with the fake tool):
  - "A queued run reports progress and its result";
  - "Cancelling the running job stops the tool and reports cancelled";
  - "Destroying the queue stops a running tool and returns";
  - "A CPU-only policy runs without asking for a device".
- Size: about 400 lines. **Risky:** a worker, a subprocess and cancellation at destruction. Use
  Opus for the review.

### B10. App: Merge ▸

- `FilmStrip` gets `setMergeMenuFiller(std::function<void(QMenu&, const QStringList&)>)`, as
  `setExportPresetMenuFiller` does. `MainWindow` adds **Merge ▸** to the File menu.
- The filler reads `ExternalToolStore::standard()` when the menu opens:
  - each tool is an action, disabled with a tooltip naming the missing programs, or when fewer
    than two shots are selected;
  - a separator, then **Edit Tools File…**: it creates the file with an empty `tools` list if
    missing, then `QDesktopServices::openUrl`.
- When a tool is chosen:
  - the reference is the open shot when it is in the selection, otherwise the first selected;
  - the open shot's pending edit is finished first;
  - the run uses saved settings, with the same note as `exportShots` when unsaved edits are left
    out;
  - the status line shows "Merging 5 shots with Hugin panorama: running cpfind (2 of 7)…",
    with Cancel.
- On success: `filmStrip_->refreshFolder()`, then `setActive(result)` once it is listed, and a
  status message.
- On failure: a `QMessageBox::warning` with the failed step and **Show Log**, which opens the
  log file.
- A seam for tests: `setExternalToolPrompts` lets tests skip the message box.
- **Tests** (`tests/test_MainWindowExternalTools.cpp`, a widget test, `[app][window][tools]`;
  `ARRAW_CONFIG_DIR` holds a fake-tool tool):
  - "Merge lists the tools, the built-ins first";
  - "Merge is disabled for one shot, and a tool with missing programs is disabled with the
    reason";
  - "Merging selected shots writes the result beside the first and selects it";
  - "The open shot is the reference when it is selected";
  - "A failing tool shows the step and offers the log";
  - "Cancel stops the run and leaves no result".
- Size: about 550 lines.

### B11. Real tools, CI and docs

- `tests/fixtures/make_fixtures.py` makes two sets of small 16-bit TIFFs:
  `tests/fixtures/external-tools/pano-{1,2,3}.tif` (overlapping crops of one generated scene,
  textured enough for `cpfind`, with a focal length in EXIF so `pto_gen` knows the field of view)
  and `stack-{1,2,3}.tif` (one scene with a different band sharp in each). One extra case uses a
  frame exported from a fixture DNG whose source lacks `FocalLengthIn35mmFilm`.
- `tests/test_ExternalToolsReal.cpp` (`[tools][real][slow]`), skipping when the programs are
  missing:
  - "The Hugin preset stitches three overlapping frames into one wider image";
  - "The focus-stack preset keeps the sharpest band of each frame";
  - "pto_gen reads a sensible field of view from a DNG-derived frame".
- Tune the built-in templates until both pass. This is the step that validates the templates.
- `tools/ci/install-deps.sh`: `hugin-tools`, `enblend` and `enfuse` (a package of its own on
  Ubuntu 26.04) are already there.
- Docs:
  - ADR 063 becomes accepted;
  - `external-tools-plan.md`: step 1 done;
  - `desired-features.md` ("What it is not"): Arraw hands frames to external tools;
  - README and ADR 006: `external-tool`;
  - `parked-ideas.md` (External editors): templates and tool detection are reusable.
- Size: about 300 lines. **Note:** the sandbox image must be rebuilt (`just sandbox-build`)
  before this step runs in the container.

## Files touched

| Step | Files |
|---|---|
| B0 | `docs/adr/063-…` (new), `docs/ideas/external-tools-plan.md` |
| B1 | `include/ExternalTools.h`, `src/core/ExternalTools.cpp` (new); `CMakeLists.txt`; `tests/test_ExternalTools.cpp` (new), `tests/CMakeLists.txt` |
| B2 | `src/core/ExternalToolsJson.{h,cpp}` (new); `include/Diagnostics.h`, `src/core/Diagnostics.cpp`; `tests/fixtures/config/external-tools/v1/*.json`; `tests/test_ExternalToolsJson.cpp` (new) |
| B3a | `src/core/ConfigFileLock.{h,cpp}` (new), `src/core/ExportPresetStore.cpp`; `CMakeLists.txt` |
| B3b | `src/core/ExternalToolStore.cpp` (new), `include/ExternalTools.h`; `tests/test_ExternalToolStore.cpp` (new) |
| B4 | `include/ExternalToolRun.h`, `src/core/ExternalToolRun.cpp` (new); `tests/test_ExternalToolRun.cpp` (new) |
| B4b | `include/ImageExport.h`, `src/core/MetadataEmbedding.cpp`; `tests/test_ImageExport.cpp` |
| B5 | `src/core/ToolProcess.{h,cpp}` (new); `tests/support/FakeTool.cpp` (new), `tests/test_ToolProcess.cpp` (new), `tests/CMakeLists.txt` |
| B6 | `include/Sidecar.h`, `src/core/Sidecar.cpp`; `tests/test_Sidecar.cpp` |
| B7 | `include/ExternalToolRun.h`, `src/core/ExternalToolRun.cpp`; `tests/test_ExternalToolRun.cpp` |
| B8 | `src/cli/ExternalToolCommand.{h,cpp}` (new), `src/cli/Command.cpp`, `CMakeLists.txt`; `tests/test_Cli.cpp`, `tests/cli/ExpectExit.cmake`, `tests/CMakeLists.txt` |
| B9 | `src/app/ExternalToolQueue.{h,cpp}` (new), `CMakeLists.txt`; `tests/test_ExternalToolQueue.cpp` (new) |
| B10 | `src/app/ui/FilmStrip.{h,cpp}`, `src/app/ui/MainWindow.{h,cpp}`; `tests/test_MainWindowExternalTools.cpp` (new), `tests/CMakeLists.txt` |
| B11 | `tests/fixtures/make_fixtures.py`, `tests/fixtures/external-tools/*`, `tests/test_ExternalToolsReal.cpp` (new); `tools/ci/install-deps.sh`; `docs/adr/063-…`, `docs/adr/006-…`, `docs/ideas/external-tools-plan.md`, `docs/desired-features.md`, `docs/ideas/parked-ideas.md`, `README.md` |

## Risks

- **The Hugin chain on real photographs.** `cpfind` may find too few control points on thin
  overlaps, and `pto_gen` guesses a 50° field of view without EXIF (B4b writes the 35 mm focal
  length where Arraw knows it). Lens geometry correction changes the effective field of view
  slightly, which Hugin's optimiser absorbs. Users can copy a built-in
  into a custom tool and adjust it. B11 pins a working default on synthetic frames only.
- **`enfuse` option spelling** differs between versions (`--exposure-weight` against older
  `--wExposure`). The built-in uses the current one. An old install fails with a clear log, and
  a custom tool is the way out.
- **Disk use.** A 30-frame panorama of 24 MP frames is about 4 GB of 16-bit TIFFs in the working
  folder. The folder is beside the sources and removed on success, and `workRoot` moves it.
- **Panorama results have transparent borders** (alpha). Arraw opens RGBA TIFFs, and cropping is
  the user's job.
- **Folder watcher noise.** The hidden working folder changes the source folder while the run
  goes on, which may trigger refreshes. They are cheap, since dot folders are not listed. Watch
  for it in B10.
- **Windows.** `.exe` lookup goes through `findExecutable`, and the fake tool is compiled, so the
  unit tests run there. The real tools are not tested on Windows.

## Open questions — answered (user, 2026-12-19)

These answers take precedence over anything above that says otherwise.

1. **Provenance:** `xmpMM:Ingredients` plus `arraw:derivedBy` in the result's sidecar, as proposed.
2. **Working folder:** the **system temporary location** (`QStandardPaths::TempLocation` /
   `std::filesystem::temp_directory_path()`), not a hidden folder beside the sources. Before a run,
   check the free space against the expected size of the frames, and fail early with a clear
   message when it is short. Keep the folder when the run fails (and say where it is); remove it
   when the run succeeds.
3. **CLI command:** `tool run NAME`, with `tool list` and `tool show NAME` beside it (not
   `external-tool`).
4. **Custom tools in the app:** **a dialog now**, not only *Edit Tools File…*. The dialog lists
   the built-in tools (read-only) and the custom ones, and adds, edits, duplicates and removes
   custom tools: name, steps (program and arguments, with the placeholders), result kind, and a
   check that each program can be found. It writes through `ExternalToolStore`. *Edit Tools
   File…* can stay as a secondary action. This is a step of its own (B10b) after the Merge menu.
5. **Frame encoding:** Adobe RGB 16-bit, as proposed.
6. **Frame base look:** the `linear` base look, as proposed.
