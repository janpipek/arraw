# Exports go through one renderer and one export batch in the library

Status: accepted by the user, 2026-12-23; accepted with amendments, 2026-12-19 (revised the same day after the review
(`docs/reviews/claude-opus-5-5_2026-12-19_export-batch-plan.md`) and amended by the user's
answers to the plan's open questions). The plan is
[export-batch-plan.md](../ideas/export-batch-plan.md) (roadmap step (b)). The external-tool hook
([external-tools-hook-plan.md](../ideas/external-tools-hook-plan.md)) is its first new user.

The roadmap (`docs/ideas/architecture-roadmap.md`, 2026-10-07) found that the CLI, the app and
Python each carry their own export orchestration and GPU policy, and that the copies disagree.
Today:
- `arraw-cli export` creates a `GpuContext`, falls back and refuses software in
  `ExportCommand.cpp`;
- `ExportQueue` does the same in its own `GpuExport`;
- `PreviewRenderer` does it again in `GpuPreview`;
- the CLI obeys `ARRAW_DISABLE_GPU` and the app `ARRAW_PREVIEW_DEVICE=cpu`;
- the CLI refuses a second file of one stem while the app numbers it;
- the CLI fails a file whose sidecar cannot be read while the app exports it without its edits.

The user decided that the shared layer lives **inside core `arraw`**, behind a **public device
interface that `arraw-gpu` implements**, with core never linking the GPU (ADR 018 stands). Step
(b) builds that layer before batch export and the external-tool hook. This ADR decides its shape.

## Decision

### 1. One concrete facade over one small interface

`include/RenderDevice.h` declares an abstract `RenderDevice`:
- `info()`: backend, device name, and whether it is a software rasteriser;
- `lost()`;
- `develop(source, state, lens, request, progress) -> ImageBuffer`: a whole render to the
  effects, read back to the host.

`RenderDeviceInfo::backend` is a string, so no GPU type reaches a public header.

`openRenderDevice(policy, environment, factory)` in the same header applies the policy (§2, §3)
and calls a `RenderDeviceFactory` (`std::function<std::unique_ptr<RenderDevice>(std::string&
problem)>`) at most once. It returns the device or a `DeviceProblem`.

`include/Renderer.h` declares the concrete `Renderer`, built from a `DevicePolicy`, a factory, a
`DeviceEnvironment` (defaulting to the process's) and an optional problem observer. It opens its
device through `openRenderDevice`. Exports render through `Renderer`, never through a device.

`arraw-gpu` implements the interface once, as `GpuRenderDevice` over a `GpuContext`
(`src/gpu/GpuRenderDevice.h`), with the factory `gpuDeviceFactory(backend, adapter)`. Whoever
links `arraw-gpu` (the CLI, the app, later Python) passes a factory in. Without a factory,
`Renderer` is the CPU alone, which is all core needs on its own.

The interface has whole renders only. Checkpoints, ladders, uploads and taps stay out, because no
caller of the facade needs them and they would bring `DeviceImage` into the public API.

### 2. ADR 017's policy lives in `Renderer`

`DevicePolicy {preference: Auto | Cpu | Gpu, fallBack, allowSoftware}`:
- **`Auto`** uses the GPU where the platform does by default (`gpuUsedByDefault()`, now in core:
  CPU on Windows until D3D11 passes the parity suite) and unless the switch below is on.
  `fallBack` is true.
- **`Cpu`** never calls the factory.
- **`Gpu` with `fallBack` false** is `--device gpu`/`gpuN`: no device is an error before any
  input, and a GPU failure fails that input.
- **`Gpu` with `fallBack` true** is the app with an adapter chosen in Settings: it is tried
  whatever the platform default, and falls back.
- **`Gpu` with `fallBack` true and the switch on** does not try a device: the switch wins.
- **A software rasteriser** is refused unless `allowSoftware`.
- **A failed input** under fallback is redone on the CPU with a `GpuFallback` notice, and the next
  input tries the device again.
- **A lost device** is dropped for good, and the rest is on the CPU.

**Problems are values, not sentences.** Core reports a `DeviceProblem` (`Disabled`,
`PlatformDefault`, `Unavailable`, `SoftwareRefused`, `InputFailed`, `LostDuringInput`, `Lost`,
with the exception text or device name as detail) in `RenderStatus` and `RenderOutcome`, and
live to the observer. Each front end words it: the CLI through `describe` ("…pass
--allow-software to accept it"), the app through `describeForApp` ("Software rasteriser refused:
X", "GPU device lost"). Their current sentences, and the CLI's wording of the platform default as
the switch, are kept.

### 3. One environment switch

`ARRAW_DISABLE_GPU` (`disableGpuVariable`, `disablesGpu`, `gpuDisabledByEnvironment()` in
`RenderDevice.h`) governs every front end. Any value but empty or `0` keeps the graphics stack
out: under `Auto` it is a CPU fallback with one notice, under `Cpu` it is redundant, under `Gpu`
with fallback (the app's chosen adapter) it is the CPU, and under `Gpu` without fallback it is
the front end's usage error (the CLI's exit 2, as ADR 017 says). Policy functions take a
`DeviceEnvironment {gpuDisabled, gpuByDefault}`, so tests need not set the process environment.

Core reads only `ARRAW_DISABLE_GPU`. The app's `ARRAW_PREVIEW_DEVICE=cpu` stays a deprecated
alias read only in `src/app` (`cpuForcedByEnvironment`), so the CLI's behaviour does not change;
it is to be removed later.

### 4. Lifecycle, threads, and what the device is blamed for

- **Lazy.** The factory is called once, on the first `prepare` or `develop` call, on the
  calling thread. A `Renderer` with a device belongs to that thread and is destroyed there
  (ADR 015). The queue and the preview make theirs on their worker threads, and the CLI makes its
  own on the main thread. `prepare()` creates the device eagerly and returns a `RenderStatus`. It
  does not log. The CLI logs from it, so it can say which device is used before any input.
- **Host first.** `develop` plans on the host (`planFor`) before it calls the device. Settings the
  plan rejects, and files that do not decode (the caller decodes), fail the input on either
  device, and are never logged as a GPU fallback. Only the device's own `develop` sits inside the
  "the GPU could not" handler (ADR 017).
- **Cancellation** (`Cancelled`, ADR 042) passes through and is never a fallback.
- **The preview** (`PreviewRenderer`) renders through checkpoint ladders on the device, with uploads
  per pyramid level and samples at taps (ADR 045, ADR 035). It opens its device with
  `openRenderDevice`, so it shares the policy without a preview API on `Renderer`, and reaches
  the `GpuContext` through `gpuContextOf(RenderDevice&)` in `arraw-gpu` at each call, never
  caching it. On a loss it drops ladders and uploads before the device. Its ladder rendering
  stays device-specific until
  the facade owns the ladders, which `pipeline-restructuring-plan.md` leaves to the stage-table
  work of roadmap (c).

### 5. The export batch

`include/ExportNaming.h` and `include/ExportBatch.h` describe an export as data:

- **`ExportItem`:**
  - the input file;
  - optionally the document as the front end holds it (an open, edited photograph) and pixels
    already decoded for it with the options they were decoded with (`SharedPixels`), used only
    when `decodeOptionsFor` matches;
  - optionally an explicit destination;
  - the shot's companions.

  Without a document, the item opens from the file and its sidecar.
- **Partial edits** are an `ExportEdit`, `std::function<Photo(Photo, DiagnosticLog&)>`, applied
  after opening and the snapshot and before the lens is resolved. Examples are the CLI's flags and
  the hook's frame recipe. The library's edit rules (`Edits.h`) do the work inside it. A value
  type was considered and rejected: the CLI edits by setting keys and the hook by copy sections,
  and one type covering both would be a third vocabulary.
- **`ExportSpec`:** request, options, metadata selection, sidecars on or off, snapshot, marks
  filter, edit, naming, `CollisionPolicy` and lens database. `exportSpecOf(ExportSettings)` maps
  the dialog's and presets' settings onto it.
- **Naming:** `ExportNaming {folder, format, DuplicateNames}`. `Number` is the app's `_2`, `_3`
  (`targetPaths`). `Refuse` is the CLI's rule: a second file of a stem is refused once the first
  was written. There is one numbering style, `_N` (`numberedPath`); `uniquePath` gives the first
  free name for generated results such as the hook's. Names are built from path parts and
  compared as UTF-8, never through the narrow code page.
- **`CollisionPolicy`:** `Refuse`, `Overwrite` or `Skip`. Under every policy, a destination that
  is an input or a companion of the batch is refused.
- **Preflight:** `preflightExports` is a dry run of those checks, writing nothing. The app counts
  existing files with it before asking Replace / Skip. `runExportBatch` repeats each check at the
  item's turn, so a file that appears meanwhile is not overwritten by mistake. The app gets this
  too, since its queue runs whole batches (§6).
- **Running:**
  - `exportPhoto` exports one item and never throws;
  - `runExportBatch` runs items in order, continuing past failures;
  - progress is reported as `(index, count, Progress)`, cancellation comes through a
    `ProgressChannel`, and each `ExportFileResult` is handed over as its file ends.
- **Problems are structured.** An `ExportProblem` (exists, is an input, written
  earlier, sidecar unreadable, snapshot missing, metadata unwritable, other) comes with the
  conflicting path. **Each front end words it**, so the CLI keeps
  "pass --overwrite to replace it" and the app keeps its dialogs.
- **Diagnostics.** `exportPhoto` sends open, snapshot, edit, lens and metadata entries live to the
  caller's log, in the CLI's order, and collects them per file (lens entries as `lensNotices`).
  Decode entries are collected but not logged live. Device problems go to the `Renderer`'s
  observer and the result's `deviceProblem`, never to the warnings.

### 6. Who uses it

- **`arraw-cli export`:** expands inputs into items, maps `--device` to a `DevicePolicy` (through
  `DeviceOptions`, shared with later commands), passes its flags as the `ExportEdit`, and words
  the problems. Its messages and exit codes do not change.
- **`ExportQueue`:** runs `runExportBatch` on its worker through its own `Renderer`, one job (items
  plus one shared spec) at a time, reporting per file and cancelling between files. A single
  export is a batch of one. `MainWindow` builds items and uses preflight for its batch export.
- **`PreviewRenderer`:** the device lifecycle and policy, as §4 describes.
- **The external-tool hook:** a batch with explicit destinations into a working folder and the
  frame recipe as its edit.
- **Python:** not in this round. The batch binding, on the CPU first, and GPU export (passing a
  factory once `_arraw` links `arraw-gpu` and the roadmap's open points on wheel size and creating
  a `QGuiApplication` on an offscreen platform are settled) come in a plan of their own. Roadmap
  (b) stays open for Python until then.

## Alternatives considered

- **The facade in `arraw-gpu`.** Core and Python could not use it without linking the GPU, against
  the roadmap's decision and ADR 018.
- **A template over the device type** (`Renderer<Device>`) instead of an interface. It removes a
  virtual call per render, which costs nothing next to a render, and puts the policy code in
  headers. Rejected under the project's "templates only if they simplify" rule.
- **The whole preview API on `RenderDevice`** (ladders, uploads, taps, brush-coverage queries),
  with a CPU implementation too, making `PreviewRenderer` device-agnostic. This is the right end
  state, but it is a large change of a delicate class and needs `DeviceImage` or an opaque handle
  in the public API. It is left for roadmap (c), when the facade owns the ladders.
- **A value type for partial edits.** See §5.
- **Sentences in `Renderer`.** One wording cannot serve the CLI ("pass --allow-software") and the
  app ("Software rasteriser refused") at once; structured problems can.
- **`device()`/`deviceFailed()` on `Renderer` for the preview.** It would put preview-only API on
  the public facade; a shared `openRenderDevice` gives the same single policy.
- **A fourth collision policy, `Unique`, with its own `-N` style.** Only the hook needs it, and a
  second numbering style for one idea would confuse; the hook calls `uniquePath`.
- **Unifying the naming rules, or the unreadable-sidecar rule, silently.** These are behaviour
  changes for one front end, so they are asked about in the plan instead.

## Consequences

- One place decides GPU or CPU. ADR 017's rules apply to the app's exports and previews too, and
  `ARRAW_DISABLE_GPU` works everywhere. `ARRAW_PREVIEW_DEVICE=cpu` still works in the app only.
- `src/app/ExportPaths.*` and the CLI's `extensionFor`, `pathKey` and `sameFileIn` move to core.
  `arraw::passesMarksFilter` is in core (`MarksFilter.h`); `cli::passesFilter` stays as a thin CLI
  wrapper (`src/cli/ShotInputs.h`). The CLI's private
  `ExportRequest` is renamed `ExportArguments`.
- `gpuUsedByDefault()` moves from `GpuContext.h` to `RenderDevice.h`.
- `PreviewRenderer` and `ExportQueue` take a `DevicePolicy` and a `RenderDeviceFactory` instead of
  `Device`, `AppSettings` and `GpuContextFactory`. `ExportQueue` also takes a `LensDatabaseSource`,
  a `DeviceEnvironment`, `onProgress` and `onFinished` (`src/app/ExportQueue.h`).
  Tests build a factory over the test backend with `allowSoftware`. `createAppGpuContext` is
  replaced by `appDevicePolicy`/`appDeviceFactory`.
- The CLI's device options (`--device`, `--gpu-backend`, `--allow-software`, the usage error under
  the switch, the application kind) live in `src/cli/DeviceChoice.h`.
- Behaviour changes in the app (user's answers): a shot's companions are protected from a batch
  export, and an unreadable sidecar fails the file.
- New behaviour comes from adding a field or a step to the batch, not from a fourth loop.
- `gpuContextOf` is the one `dynamic_cast`. It goes away with §4's end state.

## Amendments (2026-12-19)

Sources are named per bullet. Where a bullet differs from a section above, the bullet wins (it
matches the code).

- **A shot's companions are protected** from a batch export, in the app too (user's answer).
- **An unreadable sidecar fails the file everywhere**, the app included (`SidecarUnreadable`;
  user's answer).
- **Python is not in this round.** Roadmap (b) stays open for it (review finding 19).
- **`ARRAW_PREVIEW_DEVICE=cpu`** is a deprecated alias read in `src/app` only;
  `ARRAW_DISABLE_GPU` works in every front end (architect's decision, plan, "Review resolution").
- **Signature changes as built:**
  - §5, problems: `ExportProblem` is None, DestinationExists, DestinationIsInput,
    DestinationWrittenEarlier, SidecarUnreadable, SnapshotMissing, MetadataUnwritable and Other
    (`include/ExportBatch.h`). There is no "read by the batch" value, and MetadataUnwritable
    is added. `preflightExports` reports a `PreflightState`: Ready, Exists, IsInput or Duplicate.
  - §4: `Renderer::prepare()` returns a `RenderStatus` (`include/Renderer.h`) and does not log;
    the CLI logs from it.
  - `Renderer::develop` takes a `subject` path, and the observer is called as
    `(const DeviceProblem&, const std::filesystem::path& subject)`.
