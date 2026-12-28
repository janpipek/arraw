# Review: export batch plan (roadmap step (b)) and external-tool hook step 1

Reviewer: Claude Opus 5.5, 2026-12-19, branch `external-tools`.
Reviewed: `docs/ideas/export-batch-plan.md` (A1–A12),
`docs/adr/062-exports-go-through-one-renderer-and-one-export-batch-in-the-library.md`,
`docs/ideas/external-tools-hook-plan.md` (B0–B11), `docs/ideas/external-tools-plan.md`.
I checked them against the code on this branch. The plans and the code were not modified.

## Verdict

The direction is sound. A concrete `Renderer` in core over one abstract `RenderDevice`, the GPU
implementation in `arraw-gpu` handed in through a factory, and an export batch as data together
fit the roadmap decision and ADR 018. The "verified" section is accurate almost line for line.
The step order (environment switch, then facade, then each front end, then naming, then batch)
is a sensible refactor sequence.

Before implementation starts, the issues below need fixing in the plan. Three of them would make
a step marked "no behaviour change" change behaviour (findings 1–3). One would leave the app on the
GPU when the environment says CPU (finding 2). The rest are size, gaps and simplifications.

## Findings, most severe first

### 1. High: one `Renderer` cannot produce today's reason strings for both the CLI and the app

The plan has `Renderer` word the software refusal "as `Notice::GpuSoftwareRefused`" (A2). It also
says that the preview's and the queue's strings stay unchanged (A6: "Software rasteriser
refused: …"). These two requirements contradict each other.
- `describe(GpuSoftwareRefused)` (`src/core/Diagnostics.cpp:44`) gives "'X' is a software
  rasteriser, not a GPU; pass --allow-software to accept it". That sentence names a CLI flag.
- The app's string comes from `createHardwareContext`/`createAppGpuContext`
  (`GpuContext.cpp:972`, `AppSettings.cpp:144`): "Software rasteriser refused: X".
- The lost-device suffix differs too. The CLI has "(the device is lost, so the rest of the batch
  is exported on the CPU)" (`ExportCommand.cpp:1365`). `ExportQueue` has "(the device is lost, so
  the rest is exported on the CPU)" (`ExportQueue.cpp:66`). `PreviewRenderer` has "GPU device
  lost".

Options:
- (a) `RenderStatus`/`RenderOutcome` carry a structured reason (an enum plus the device name and
  the exception text), and each front end words it. This matches how the plan already treats
  `ExportProblem`. Recommended.
- (b) Accept one wording and list the changed strings as a behaviour change. This needs the
  user's agreement, and any test that asserts the strings changes with it.
- (c) The policy carries wording callbacks. This works but is clumsy.

### 2. High: `appDevicePolicy` as specified ignores the environment switch when an adapter is chosen

- A1 defines `triesDevice(Gpu)` as true "whatever the switch says".
- A3 maps a preferred adapter to `Gpu` with `fallBack`.
- Today `cpuChosen` (`MainWindow.cpp:151`) returns CPU whenever `ARRAW_PREVIEW_DEVICE=cpu` is
  set, even with `settings.gpu`.

So a user with a preferred adapter who sets `ARRAW_DISABLE_GPU=1` (or the alias) would get the
GPU. That is a regression, and it goes against ADR 062 §3 ("governs every front end"). A5 says
"`cpuChosen` folded into the policy" but A3, where the function is written, does not mention it.

Fix: `appDevicePolicy` returns `Cpu` when `gpuDisabledByEnvironment()` is true, or when CPU-only
is set, or when `!gpuUsedByDefault() && !settings.gpu`. Add that case to the A3 test. Also make
sure a CPU outcome carries an empty `fallbackReason`, as today. The existing assertion
`REQUIRE(result.fallbackReason.empty())` (`test_ExportQueue.cpp:254`) pins it, and the
preview's tooltip shows the reason.

Also consider defining `Gpu` + `fallBack` + switch on as "CPU, with the switch as the reason"
inside `Renderer`, instead of "always tries". The current definition leaves a trap for every
future front end.

### 3. High: A1 changes CLI behaviour without saying so

`gpuDisabledByEnvironment()` also honours `ARRAW_PREVIEW_DEVICE=cpu`, and A1 moves the CLI onto
it. After that, the alias makes `arraw-cli export` (auto) fall back, makes `--device gpu` a usage
error (exit 2), and makes `gpu-test` fail. The plan lists only "the app now also honours
`ARRAW_DISABLE_GPU`" as a behaviour change.

Options:
- (a) The CLI reads only `ARRAW_DISABLE_GPU` (`disablesGpu(getenv(disableGpuVariable))`), and only
  the app's policy reads the alias.
- (b) Accept it and record it in ADR 017/062 and the README.

Related: the widget suite sets the alias for the whole process (`tests/test_SettingsDialog.cpp:24`,
which is that suite's `main`). Its replacement, or the coexistence of the two variables, belongs
in A1. The planned "one case for each variable" in `test_SettingsDialog` has to set and restore
the environment inside the case.

### 4. Medium: the app's preflight would protect companions, so A7/A9 are not "no behaviour change"

ADR 062 §5 and A7 refuse every destination that is "an input or a companion". `exportShotsImpl`
checks only the primaries (`MainWindow.cpp:3652`), and `targetPaths` avoids only the sources.
Today, exporting a RAW+JPEG shot as JPEG into its own folder counts `IMG_1.jpg` (the companion) as
"existing", and Replace all overwrites the camera JPEG. If preflight protects companions, this
becomes "skipped: would overwrite a photograph". That is a good change, but it is a behaviour
change, and app items need their companions filled in (`ExportItem.companions`) for it to work.
Ask the user, and list the change under A9.

### 5. Medium: diagnostics routing in `exportPhoto` is underspecified, and it decides message parity

- The CLI records the open, lens, GPU-fallback and metadata diagnostics live into its stream log,
  and discards the decode log (`ExportCommand.cpp:1345`).
- The app turns every entry of its job log into `ExportResult::warnings`, decode warnings
  included (`ExportQueue.cpp:118`, `:142`). It keeps only non-Info lens entries, as
  `lensNotices`.
- If `Renderer::develop` logs `GpuFallback` into the log `exportPhoto` was given, the app's
  results gain a new warning.

A8 should state exactly which log each class of entry goes to:
- forwarded live to the caller's log (CLI order);
- collected per file;
- never shown as an app warning (GPU notices, which the app shows as `fallbackReason`).

A8 should also state whether the decode log is discarded only for documents that core opened.
The `--log-format json` order tests depend on these rules (plan, Risks).

### 6. Medium: A10 is the riskiest step and is too large. Split it

`runExportBatch` plus moving the CLI onto it is about 550 lines. It touches the CLI's most heavily
pinned behaviour: collision order, `written` recorded only on success, filter before collision,
`BatchFinished` totals and JSON order. Split it:
- **A10a:** `runExportBatch` and `passesMarksFilter` in core, with its own tests, unused.
- **A10b:** the CLI on it, with no new tests, all `test_Cli.cpp` export cases unchanged.

For the same reason, consider splitting A7:
- naming moved to core (pure move, with `test_ExportPaths` renamed);
- `CollisionPolicy`/`uniquePath`/preflight, plus the MainWindow change.

B3 should also split:
- the `ConfigFileLock` extraction, a pure refactor with the presets tests as the safety net;
- `ExternalToolStore`.

### 7. Medium: CLI device arguments need extracting in A4, or B8 duplicates them

B8 wants `--device`, `--gpu-backend` and `--allow-software`, the OpenGL-implies-GPU rule, the
"cannot be used while ARRAW_DISABLE_GPU is set" usage error (`ExportCommand.cpp:1081`–`:1094`),
and the application-kind choice (`runExportCommand`, `:1522`) "as in export". A4 extracts only
`policyOf(DeviceChoice, allowSoftware)`. A4 should move the parsing, the usage error and
`applicationKindFor(...)` into `DeviceChoice.{h,cpp}` (or a `DeviceOptions` helper), so B8 reuses
them unchanged.

### 8. Medium: the app does not get the batch's collision check at each file's turn

ADR 062 §5 says `runExportBatch` "repeats each check at the item's turn, so a file that appears
meanwhile is not overwritten". The app keeps a per-file job queue that calls `exportPhoto`
directly (A9), so it gets none of this. Two queued app exports into one folder can still
overwrite each other, as today. Either:
- (a) say plainly in the ADR that the app's guarantee is preflight-time only; or
- (b) make an `ExportQueue` job a batch (items plus a shared spec) that runs `runExportBatch` on
  the worker. That also gives the app per-file progress and a cancel point between files, which
  it lacks today (`cancelQueued` only drops jobs that have not started).

Option (b) is cleaner, and it is no bigger than A9.

### 9. Medium: windows paths: the moved naming code is not Unicode-safe

`withSuffix` builds `path.string() + "." …` (`src/app/ExportPaths.cpp:37`), and `targetPaths` uses
`source.stem().string()` and `generic_string()` (`:56`, `:65`). On Windows, `.string()` goes
through the narrow code page. It mangles or throws for names the code page cannot represent,
which the CLI's own comment warns about (`ExportCommand.cpp:1249`). Moving these functions into a
public core header (and then into Python, A12) is the moment to build names from path parts and
compare keys in UTF-8/UTF-16. Add a non-ASCII naming test to A7.

The hook has the same problem. `ToolStep::argv` is `std::string`, so placeholder expansion must
use `u8string()` and pass to `QProcess` through `QString::fromStdU16String`/`fromUtf8`, not
`.string()`. B1 has a non-ASCII test, but it does not say how a path becomes an argument. A
Windows user's "script" (`.bat`/`.cmd`/`.ps1`) cannot be started as a plain argv. Mention it, or
document `cmd /c` as the custom template for it.

### 10. Medium: the result rename in B7 can overwrite despite "never overwrites"

`uniquePath` followed by `std::filesystem::rename` races, and `rename` replaces an existing file
on POSIX. Use a non-replacing move: `QFile::rename`, which refuses if the target exists, or
`link`+`unlink`, or `renameat2(RENAME_NOREPLACE)`. On failure, retry with the next number. Copy
and delete across file systems needs the same guard. Add a test where the chosen name appears
between choosing and moving (a seam), or at least one asserting that an existing file is
untouched.

### 11. Medium: B7/B11: `pto_gen` field of view on RAW-derived frames is untested

B11's fixtures are synthetic TIFFs with a focal length in EXIF. Real frames come from RAWs. Many
RAWs (Canon CR2 among them) carry `FocalLength` but no `FocalLengthIn35mmFilm`.
`MetadataEmbedding.cpp:58`–`:59` copies only what exists, and `FocalPlane*Resolution` is not
carried. `pto_gen` would then guess about 50°, which is the plan's own listed risk. Arraw knows
the crop factor from lens facts (`LensFactsReader.cpp:185`, `RawImport.cpp:293`). Either:
- write `FocalLengthIn35mmFilm` into frames when it is known; or
- add an `{hfov}` scalar placeholder (`pto_gen -f {hfov}`).

Test one DNG-derived frame through `pto_gen` in B11. Lens geometry correction also changes the
effective field of view slightly. That is acceptable for Hugin's optimiser, but worth a note.

### 12. Medium: the frame recipe bakes the RAW default base look into the frames

B4 resets each frame to "the defaults of its kind". For a RAW, `defaultStateFor` includes the
Standard base look (`DevelopState.cpp:13`, hook plan "verified"). The user's decision says tone is
"left for the result". The frames, and so the stitched TIFF, get the Standard curve baked in, and
the result then opens with TIFF defaults on top. This is unavoidable in part, since step 1 is
output-referred 16-bit TIFF. Still, decide explicitly between:
- the default base look;
- a neutral/flat base look for frames, which leaves more latitude to tone the result.

Ask the user (a sixth open question for the hook plan).

### 13. Low–medium: A6 uses `Renderer` only as a device holder. Consider a lighter seam

The preview uses `device()`, `deviceFailed()`, `status()` and a `dynamic_cast` (`gpuContextOf`),
not `develop`. This adds preview-only API to the public facade.

Alternative: `PreviewRenderer` takes `DevicePolicy` + `RenderDeviceFactory` and calls two pure
core helpers that `Renderer` also uses (`triesDevice`, and `refusal(policy, info)` →
optional reason). It still reaches its context through `gpuContextOf`. That gives the same single
policy without `device()`/`deviceFailed()` on `Renderer`.

If A6 stays as written, specify two things:
- `GpuPreview` must clear ladders and uploads **before** `deviceFailed` drops a lost device;
- `GpuPreview` must not cache the `GpuContext*` across a drop.

### 14. Low: `RenderDeviceInfo::backend` must be a string in the public header

`GpuBackend` lives in `src/gpu/GpuContext.h`. A2 acceptance requires no GPU types in public
headers, so state `std::string backend` (filled by `gpuBackendName`).

### 15. Low: `prepare()` must reproduce the CLI's odd platform-default notice

Under `Auto`, the CLI logs `GpuFallback(GpuDisabled(ARRAW_DISABLE_GPU))` when the switch is on
**and** when `!gpuUsedByDefault()` (`ExportCommand.cpp:1191`–`:1196`). On Windows, that blames
the variable. A4 says "wording unchanged", so either keep the quirk deliberately or fix it with
the Windows tests in mind. Also state that, after a failed creation, every `RenderOutcome`
carries the reason (the app repeats it per export), while the CLI logs it once.

### 16. Low: two numbering styles

`DuplicateNames::Number` gives `_2` and `CollisionPolicy::Unique` gives `-2`. Hook results
(`IMG_1-pano-2.tif`) next to app exports (`IMG_1_2.jpg`) use two conventions for one idea.
Suggestions:
- use one style, `_N`, and one helper;
- drop `Unique` from `CollisionPolicy` and let the hook call `uniquePath` itself, since it is the
  only user.

Either keeps `CollisionPolicy` at the three values the front ends ask for.

### 17. Low: `ExportItem` needs the decode options of shared pixels

"Used only when `decodeOptionsFor` matches" needs the options the pixels were decoded with
(`open_->decodedOptions`, `MainWindow.cpp:3516`). Make `decoded` a
`{shared_ptr<const ImageBuffer>, DecodeOptions}` pair.

`SnapshotMissing` also needs the count of unreadable snapshots, so the CLI can keep its sentence
(`ExportCommand.cpp:1300`–`:1309`).

### 18. Low: preflight in `exportPhotoImpl` adds ceremony

The single export's "is the photograph itself" check is one `isSameFile` (`MainWindow.cpp:3485`).
Running preflight for it adds code without changing anything. Keep the direct call, and use
preflight in `exportShotsImpl` only.

### 19. Low: Python scope and the roadmap text

The roadmap's (b) says "Python gets GPU export through it". The plan defers that, with good
reasons (`_arraw` links only `arraw`, `src/python/CMakeLists.txt:20`, and the wheel size and
`QGuiApplication` questions are open). A11 must not mark (b) "done" outright. It should mark the
restructuring done and record Python GPU as deferred, with the user's answer to open question 4.
CPU-only A12 is a reasonable optional step.

### 20. Low: a third GPU device in the app

B9 gives `ExternalToolQueue` its own `Renderer`, so the app can hold three devices (preview,
export queue, tool queue). With 24 MP frames that is a lot of VRAM. Options:
- export the frames through `ExportQueue`'s worker (finding 8(b) makes that natural) and run only
  the subprocess on the tool worker;
- give the tool queue a CPU policy by default.

Ask the user.

### 21. Low: small inaccuracies in "verified"

- The thread-ownership docs are at `GpuContext.h:256`–`:285`, not `:221`–`:256`.
- `cpuForcedByEnvironment`/`cpuChosen` are at `MainWindow.cpp:142`/`:151`.
- `isListedFolder` is `isListedFolderName` (`Shot.cpp:159`).
- The ExportQueue test "Desktop CPU preference overrides automatic export rendering"
  (`test_ExportQueue.cpp:242`) builds an `AppSettings{cpuOnly}`. Under A5's constructor it must
  go through `appDevicePolicy`, or it stops testing anything.
- `createAppGpuContext`'s no-adapter path calls `createHardwareContext`, which refuses software
  itself (`GpuContext.cpp:971`). A3 must replace that call, not just drop the adapter-path check.

## Layering and style

- Core does not link the GPU. `RenderDevice`/`Renderer` live in core, and `GpuRenderDevice` lives
  in `arraw-gpu` (which links `arraw` publicly, `CMakeLists.txt:484`). That is correct and
  consistent with ADR 018 and the roadmap.
- `QProcess`/`QStandardPaths` in core is fine, since core already links Qt Core and Gui privately
  (`CMakeLists.txt:413`).
- One interface, one facade, one implementation, and no factories of factories. The
  `RenderDeviceFactory` is a `std::function`. This is within CLAUDE.md's "do not overdo it"
  guidance.
- The over-engineering risks are the preview-only facade API (finding 13) and the four-valued
  `CollisionPolicy` with a second numbering style (finding 16).

## Orchestration notes

- B1–B6 (pure templates, JSON, store, frame recipe, process helper, provenance) do not depend on
  any A step. They can run in parallel with A2–A10 to shorten the critical path. B7 needs A10
  (`runExportBatch`) and A2/A3.
- After the splits above, every step fits under about 450 lines.
- B11 cannot pass in the container. Plan a host or CI run, and keep the step out of the automatic
  loop's "build and test" gate.
- Mark A1 risky (behaviour across all three front ends) as well as A6 and A10.
