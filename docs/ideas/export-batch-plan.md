# The shared export layer (roadmap step (b)) — plan

Status: proposed, 2026-12-19, branch `external-tools`. Revised the same day after the review
(`docs/reviews/claude-opus-5-5_2026-12-19_export-batch-plan.md`); see "Review resolution".
Decision record (draft):
[ADR 062](../adr/062-exports-go-through-one-renderer-and-one-export-batch-in-the-library.md).
This is the restructuring of `architecture-roadmap.md` step (b). The external-tool hook
(`external-tools-plan.md`, step 1) is built on it, and its detailed plan is
[external-tools-hook-plan.md](external-tools-hook-plan.md). That plan's steps (B0 to B11) come
after this plan's steps (A1 to A14), except B1 to B6, which depend on no A step.

## Why

There are three export loops: `arraw-cli export`, the app's `ExportQueue`, and Python's
`open`/`develop`/`save`. There are also three GPU policies: the CLI's, the app's and the
preview's. Each loop decides on its own how to open a photograph, apply edits, pick a device,
fall back, name the file and refuse to overwrite it. The roadmap's step (b) puts one copy of
each of these in the library. The external-tool hook needs that copy: it exports frames with
partial edits, through whatever device is there, into a working folder, from the CLI and from
the app.

## Decisions

From the user (2026-10-07 roadmap, 2026-12-19 for this branch). Proposals from the architect are
marked *(proposed)*; the open questions at the end ask about the ones that change behaviour.

| Question | Answer |
|---|---|
| Where the layer lives | **Inside core `arraw`** (roadmap). Core does not link the GPU. It sees a device only through a **public interface in `include/`** that `arraw-gpu` implements. Whoever creates a device passes in a factory. |
| Shape of the device seam | One concrete facade, `Renderer`, over one small interface, `RenderDevice` (whole renders to host memory), and one free function, `openRenderDevice`, that applies the policy when a device is made. `Renderer` and the preview both call it. One implementation in `arraw-gpu`, plus fakes in tests. |
| Policy | ADR 017's rules move to core unchanged: `auto` falls back and says so once, `gpu` never falls back, a software rasteriser is refused unless allowed, a failed input is retried on the CPU, a lost device means the CPU for good, and decoding and planning happen on the host. |
| Wording | **Core reports device problems as structured values** (`DeviceProblem`: a kind plus a detail). Each front end words them, so the CLI, the export queue and the preview keep their current sentences. This is the same rule as `ExportProblem`. |
| Lazy context | The device is made on first use, on the thread that uses it. `prepare()` makes it eagerly for the CLI, which reports the device before any input. |
| Environment switch | **`ARRAW_DISABLE_GPU`** for every front end, read in core. `ARRAW_PREVIEW_DEVICE=cpu` stays as a deprecated **app-only** alias, read only in `src/app`. The CLI does not read it, as today. |
| Platform default | `gpuUsedByDefault()` (CPU by default on Windows, roadmap) moves from `GpuContext.h` to core, beside the switch. Policy functions take a `DeviceEnvironment {gpuDisabled, gpuByDefault}` value, so tests do not touch the process environment. |
| Export batch | Items (input, a document or none, optional shared pixels with their decode options, destination, companions), partial edits (`ExportEdit`), a spec (request, options, metadata, sidecars, snapshot, filter, naming, `CollisionPolicy`, lens database), preflight, progress, cancellation, and per-file results with structured problems that each front end words in its own way. |
| Naming | The app's numbering (`_2`, `_3`) and the CLI's refusal of a second file of one stem both stay, as `DuplicateNames::Number` and `DuplicateNames::Refuse`. There is **one numbering style, `_N`**, and one helper. Generated results (the hook) call `uniquePath` themselves, so `CollisionPolicy` has three values: `Refuse`, `Overwrite`, `Skip`. |
| Users | The CLI and `ExportQueue` export through the batch. **An `ExportQueue` job is a whole batch** (items plus one shared spec), run by `runExportBatch` on the worker. `PreviewRenderer` makes its device through `openRenderDevice` and keeps its ladder rendering on the GPU context. ADR 062 §4 gives the reason. |
| Python | **Deferred to a plan of its own**, CPU batch binding included. `_arraw` links only `arraw` (`src/python/CMakeLists.txt:20`), and the roadmap's open points (wheel size, `QGuiApplication` creation, the offscreen platform) are unanswered. With the factory seam in place, GPU export from Python is a factory passed in. Roadmap (b) stays open for Python until then. |
| Snapshots | Not affected. An item may name a snapshot, as `--snapshot` does today. |

## What the code does today (verified)

**CLI** (`src/cli/ExportCommand.cpp`)
- A private `struct ExportRequest` (`:176`) holds every parsed flag. Its name would clash with a
  public `arraw::ExportRequest` under the file's `using namespace arraw;`.
- Device arguments: declared at `:853`–`:866`, parsed at `:1057`–`:1076`, OpenGL implies `gpu` (`:1081`–`:1086`), and
  `--device gpu` while `ARRAW_DISABLE_GPU` is set is a usage error (`:1087`–`:1094`).
  `DeviceChoice.h` holds only `DeviceKind`, `DeviceChoice` and `parseDeviceChoice`.
- `cpuOnly` (`:1138`) is the policy: `--device cpu`, or `auto` with `ARRAW_DISABLE_GPU` or
  `!gpuUsedByDefault()`. `createContext` (`:1148`) makes one `GpuContext` and refuses a
  software one with `describe(GpuSoftwareRefused)` ("'X' is a software rasteriser, not a GPU;
  pass --allow-software to accept it", `src/core/Diagnostics.cpp:44`). `developOnDevice`
  (`:1168`) runs `developOnGpu` and then `readBack`.
- `exportAll` (`:1177`):
  - logs `GpuUsed`/`CpuUsed`/`GpuFallback` before any input (`:1185`–`:1219`). Under `auto`,
    the platform default is worded as the switch: `GpuFallback(GpuDisabled(ARRAW_DISABLE_GPU))`
    (`:1191`–`:1196`), even on Windows without the variable;
  - `--device gpu` without a device logs `GpuFailed` and exits 1 before any input;
  - expands the inputs (`:1221`) and drops a file named twice;
  - collects every input and companion into `batchFiles`;
  - then, for each input:
    - applies the marks filter (`:1255`);
    - refuses a destination that is a batch file (`:1259`), that this batch already wrote
      (`:1272`, recorded only on success at `:1391`), or that exists without `--overwrite`
      (`:1282`);
    - opens the document with its sidecar through a `SidecarWatch`, applies the snapshot
      (`:1297`–`:1311`; a missing one names the count of unreadable snapshots), then fails the
      input if the sidecar is unreadable (`:1317`);
    - applies the flags (`cli::applyEdits`), `--demosaic` and the lens flags;
    - resolves the lens into the live log, and decodes with a discarded log (`:1345`);
    - plans on the host (`:1351`);
    - develops on the GPU, falling back to the CPU per input with `GpuFallback` and the input
      as subject, adding "(the device is lost, so the rest of the batch is exported on the
      CPU)" on a loss (`:1365`);
    - writes with metadata, recognising a metadata write failure by the text "Cannot write the
      metadata" and adding "; pass --metadata none to export without it" (`:1378`–`:1385`).
- File names are `stem + extensionFor(format)` (`:126`, a copy of the app's `suffixOf`).
  `pathKey`/`sameFileIn` (`:89`, `:104`) compare paths canonically and then through the file
  system.
- `runExportCommand` (`:1522`) starts `ApplicationKind::Core` when `cpuOnly`, otherwise
  `OffscreenDevice` (or `Gui` for OpenGL).
- `ARRAW_DISABLE_GPU`: `cli::disableGpuVariable`, `disablesGpu` and `gpuDisabled`
  (`src/cli/Cli.h:58`–`:73`, `Cli.cpp:143`). The CLI never reads `ARRAW_PREVIEW_DEVICE`.

**App**
- `ExportQueue` (`src/app/ExportQueue.h:93`, `.cpp`) has one worker thread.
  - `ExportJob` (`.h:33`) has `fromSaved`, `state`, `decode`, `document`, `input`, a shared
    `source`, `request`, `options`, `path` and `metadata`. `ExportResult` (`.h:64`) has `error`,
    `warnings`, `onGpu`, `fallbackReason` and `lensNotices`.
  - `GpuExport` (`.cpp:27`) creates the device lazily through `createAppGpuContext`, falls back
    per job, and on a loss adds "(the device is lost, so the rest is exported on the CPU)"
    (`.cpp:66`); later jobs get "GPU device lost".
  - `execute` (`.cpp:86`) opens from saved settings (`openPhoto`, which only *warns* about an
    unreadable sidecar), decodes unless pixels were shared, resolves the lens into its own log
    (non-Info entries become `lensNotices`), develops, and writes. Every entry of the job log
    (open, **decode** and metadata) becomes a `warnings` line (`.cpp:118`, `:142`).
  - `cancelQueued` (`.h:131`) drops the jobs not yet started; the running one finishes.
- `MainWindow`:
  - `cpuForcedByEnvironment` reads `ARRAW_PREVIEW_DEVICE=cpu` (`MainWindow.cpp:141`), and
    `cpuChosen` (`:150`) adds `!gpuUsedByDefault() && !settings.gpu`. A CPU chosen this way
    gives an empty `fallbackReason` (`test_ExportQueue.cpp:254`);
  - the queue is built at `:227`;
  - `exportPhotoImpl` (`:3435`) is the single export: dialog, save prompt, the "is the photograph
    itself" check (one `isSameFile`, `:3485`), then one job with the open document and shared
    pixels when `open_->decodedOptions` match (`:3510`);
  - `exportShotsImpl` (`:3576`) names files with `targetPaths` (`:3649`), skips any target that
    is a primary source (`:3656`; companions are not checked, so Replace all overwrites a
    RAW+JPEG shot's camera JPEG), counts the existing ones, asks Replace all / Skip existing /
    Cancel (`:3669`), and enqueues one `fromSaved` job per file (`:3701`);
  - results are tracked per job id in `exportBatches_` and `exportNames_` (`:3727`–`:3816`),
    and Cancel calls `cancelQueued` (`:3933`);
  - its nested `struct ExportBatch` (`MainWindow.h:1168`) is a tally of the results.
- `createAppGpuContext` (`src/app/AppSettings.cpp:127`): CPU-only gives "CPU selected in
  Settings"; no adapter calls `createHardwareContext`, which refuses software itself
  (`GpuContext.cpp:971`); a missing adapter gives "Selected GPU is unavailable: X"; a software
  adapter gives "Software rasteriser refused: X" (`:144`). `SettingsDialog.cpp:70` mentions
  `ARRAW_PREVIEW_DEVICE`.
- The widget suite's `main` sets `ARRAW_PREVIEW_DEVICE=cpu` for the whole process
  (`tests/test_SettingsDialog.cpp:24`). `test_Cli.cpp` has a scoped environment guard
  (`ScopedEnvironment`, `:110`).
- `PreviewRenderer`:
  - `GpuContextFactory` (`PreviewRenderer.h:214`) is the tests' seam;
  - `GpuPreview` (`.cpp:59`–`:262`) holds the context, the uploaded pyramid levels and two device
    ladders, and its destructor clears them before the context;
  - `create` (`:226`) uses the factory or `createAppGpuContext`, and `dropIfLost` (`:238`) sets
    "GPU device lost" after clearing ladders and uploads;
  - the GPU calls are `resumeOrDevelopOnGpu`, `developOnGpu`, `drawsBrushCoverageOnGpu`,
    `sampleOnGpu` and `uploadSource`, and the CPU calls are their host twins;
  - a GPU failure is remembered per source.
- Naming (`src/app/ExportPaths.h`): `suffixOf`, `withSuffix`, `suggestedPath`, `targetPaths` (in
  `arraw::app`). `withSuffix` builds `path.string() + "."` (`ExportPaths.cpp:37`), and
  `targetPaths` uses `stem().string()` and `generic_string()` (`:56`, `:65`): narrow code page
  on Windows.

**GPU module** (`src/gpu`)
- `GpuContext` is owned by one thread (`GpuContext.h:256`–`:285`).
- `createHardwareContext` (`:422`) refuses software.
- `defaultGpuBackend` (`:41`) and `gpuUsedByDefault` (`:49`) are declared here.
- `developOnGpu` (`GpuDevelop.h`) never falls back.
- `arraw-gpu` links `arraw` publicly and `Qt6::GuiPrivate` privately (`CMakeLists.txt:484`).
- `arraw-cli-core` links `arraw-gpu` privately (`:748`).
- `arraw-app-core` links it publicly (`:638`).

**Library**
- `exportImage` (`include/ImageExport.h`) writes atomically. `isSameFile` exists.
- `ExportSettings` with `requestOf`/`optionsOf`/`selectionOf` (`include/ExportSettings.h`) is
  already in core.
- `openDocument`/`openPhoto`, `decodeOptionsFor` (`include/Photo.h:131`, `:153`) and
  `lensCorrectionFor` (`include/LensResolution.h:90`) are in core.
- `planFor` is private (`src/core/ProcessingPlan.h`), which core can use.
- `MarksFilter` is public. `cli::passesFilter` (`src/cli/ShotInputs.h:73`) reads the sidecar's
  marks.
- The app's `LensDatabaseSource = std::function<const LensDatabase&()>` (`LensSupport.h:24`) and
  the CLI's class `cli::LensDatabaseSource` (`LensOptions.h:55`) are two lazy loaders of one
  thing.

**Tests that pin today's behaviour**
- `tests/test_Cli.cpp`:
  - collisions: `:533` "--overwrite", `:559` "is the input itself", `:586` "would overwrite the
    export of", `:619`, `:659`;
  - devices: `:1243`–`:1438`, `[cli][gpu]`;
  - sidecars and filters: `:1673`, `:1907`, `:3959`, `:3969`.
- `tests/test_ExportQueue.cpp` (13 cases; "Desktop CPU preference overrides automatic export
  rendering" at `:242`) and `tests/test_MainWindowExport.cpp` (10 cases).
- `tests/gpu/test_GpuExport.cpp`: per-input fallback `:253`, decode not blamed on the GPU `:316`,
  adapters `:343`/`:356`.
- `tests/gpu/test_GpuPreviewRenderer.cpp`: factory `:84`.

## The design in one page

```
include/RenderDevice.h   DevicePreference, DevicePolicy, DeviceEnvironment,
                         currentDeviceEnvironment(), disableGpuVariable, disablesGpu(),
                         gpuDisabledByEnvironment(), gpuUsedByDefault(), triesDevice(),
                         DeviceProblem, RenderDeviceInfo, class RenderDevice (abstract),
                         RenderDeviceFactory, OpenedDevice, openRenderDevice()
include/Renderer.h       RenderStatus, RenderOutcome, class Renderer (concrete facade)
include/ExportNaming.h   suffixOf, withSuffix, suggestedPath, targetPaths, numberedPath,
                         uniquePath, DuplicateNames, ExportNaming, CollisionPolicy
include/ExportBatch.h    SharedPixels, ExportItem, ExportEdit, ExportSpec, exportSpecOf,
                         ExportStatus, ExportProblem, ExportFileResult, PreflightEntry,
                         preflightExports, exportPhoto, ExportBatchCallbacks,
                         ExportBatchResult, runExportBatch
src/gpu/GpuRenderDevice.h  class GpuRenderDevice : RenderDevice; gpuDeviceFactory(backend,
                           adapter); gpuContextOf(RenderDevice&)
src/cli/DeviceChoice.h     DeviceOptions, addDeviceOptions, parseDeviceOptions,
                           policyOf, applicationKindFor (shared by export and external-tool)
src/app/AppSettings.h      appDevicePolicy(AppSettings, DeviceEnvironment), appDeviceFactory,
                           describeForApp(DeviceProblem)
```

```cpp
namespace arraw {
enum class DevicePreference { Auto, Cpu, Gpu };
struct DevicePolicy {
    DevicePreference preference = DevicePreference::Auto; ///< Auto honours the platform default.
    bool fallBack = true;       ///< Whether a GPU that cannot is replaced by the CPU (false: --device gpu).
    bool allowSoftware = false; ///< Whether a software rasteriser is accepted.
};
struct DeviceEnvironment {
    bool gpuDisabled = false;   ///< Whether ARRAW_DISABLE_GPU is set (not 0, not empty).
    bool gpuByDefault = true;   ///< Whether the platform uses the GPU by default.
};
/// Whether the policy looks for a device: false for Cpu; for Auto when the switch is on or the
/// platform says CPU; for Gpu with fallBack when the switch is on. Gpu without fallBack always
/// does: the front end has refused that combination as a usage error before.
[[nodiscard]] bool triesDevice(const DevicePolicy&, const DeviceEnvironment&) noexcept;

struct DeviceProblem {
    enum class Kind { None, Disabled, PlatformDefault, Unavailable, SoftwareRefused,
                      InputFailed, LostDuringInput, Lost };
    Kind kind = Kind::None;
    std::string detail;         ///< The exception text, or the software device's name.
};
struct RenderDeviceInfo { std::string backend; std::string name; bool software = false; };
class RenderDevice {
public:
    virtual ~RenderDevice() = default;
    [[nodiscard]] virtual const RenderDeviceInfo& info() const noexcept = 0;
    [[nodiscard]] virtual bool lost() const noexcept = 0;
    /// Develops to the effects and reads back; never falls back (ADR 015).
    [[nodiscard]] virtual ImageBuffer develop(const ImageBuffer& source, const DevelopState& state,
                                              const LensCorrection& lens, const RenderRequest& request,
                                              ProgressChannel* progress) = 0;
};
using RenderDeviceFactory = std::function<std::unique_ptr<RenderDevice>(std::string& problem)>;
struct OpenedDevice { std::unique_ptr<RenderDevice> device; DeviceProblem problem; };
/// Applies the policy and calls the factory at most once, on the calling thread.
[[nodiscard]] OpenedDevice openRenderDevice(const DevicePolicy&, const DeviceEnvironment&,
                                            const RenderDeviceFactory&);

class Renderer {
public:
    /// Observer of each input's fallback, for front ends that log in order (the CLI).
    using ProblemObserver = std::function<void(const DeviceProblem&, const std::filesystem::path& subject)>;
    explicit Renderer(DevicePolicy policy, RenderDeviceFactory factory = {},
                      DeviceEnvironment environment = currentDeviceEnvironment(),
                      ProblemObserver observer = {});
    [[nodiscard]] bool wantsDevice() const;                       // no device is made
    const RenderStatus& prepare();                                // makes the device now
    [[nodiscard]] RenderOutcome develop(const ImageBuffer&, const DevelopState&, const LensCorrection&,
                                        const RenderRequest& = {}, ProgressChannel* = nullptr,
                                        const std::filesystem::path& subject = {});
    [[nodiscard]] const RenderStatus& status() const noexcept;    // {deviceReady, info, problem}
};
// RenderOutcome {image, onGpu, problem}: problem is None on the GPU and under a Cpu policy, the
// device's standing problem when there is none, or this input's InputFailed/LostDuringInput.
}
```

The signatures are a sketch: an implementing step may rename them, but must keep the
responsibilities and record any change in ADR 062.

### Where an export's diagnostics go

`exportPhoto(item, spec, renderer, log, progress)` routes each class of entry like this. The CLI
passes its stream log as `log`; the app passes `discardedDiagnostics()` and reads the result.

| Entries | Live to `log` (in this order) | Collected in `ExportFileResult` |
|---|---|---|
| Open (sidecar, metadata read) | yes | `warnings` |
| Snapshot, edit (`spec.edit`, e.g. the CLI's flags) | yes | `warnings` |
| Lens resolution | yes | `lensNotices` (non-Info only) |
| Decode (`loadImage`) | **no** (the CLI discards it today) | `warnings` (the app shows them today) |
| Device fallback | no: the `Renderer`'s observer, which the CLI sets | `onGpu`, `deviceProblem` |
| Metadata write (`exportImage`) | yes | `warnings`; a write failure is `MetadataUnwritable` |

A device problem never becomes a `warnings` line. The decode log is collected only when core
decodes; shared pixels have none.

## Steps

Each step:
- builds with `ARRAW_BUILD_PREFIX=container- just build`;
- passes `arraw-tests` and `arraw-widget-tests` (`QT_QPA_PLATFORM=offscreen`), and
  `arraw-gpu-tests` where a device exists;
- passes `just format-check`;
- is reviewed before it is committed.

Known failures that are not regressions: `test_MaskOverlay.cpp:828/829` in the container, and the
flaky `test_Progress.cpp:369`. Test names are Catch2 `TEST_CASE` names, and their tags follow the
file's existing ones. "No behaviour change" means every existing test passes unchanged, except
for mechanical construction changes listed in the step. Every step stays under about 500 changed
lines; a step that grows past 600 stops and is split.

### A1. One environment switch and the device policy in core (risky: all front ends)

- New `include/RenderDevice.h` (first part) and `src/core/RenderDevice.cpp`:
  - `DevicePreference`, `DevicePolicy`, `DeviceEnvironment`, `currentDeviceEnvironment()`;
  - `disableGpuVariable` (`"ARRAW_DISABLE_GPU"`), `disablesGpu(const char*)`,
    `gpuDisabledByEnvironment()`. These read **only** `ARRAW_DISABLE_GPU`;
  - `gpuUsedByDefault()`, moved from `GpuContext.{h,cpp}` (`GpuContext.h` keeps no copy; its
    users include `RenderDevice.h`);
  - `triesDevice(const DevicePolicy&, const DeviceEnvironment&)` as sketched above.
- `src/cli/Cli.{h,cpp}`: drop `disableGpuVariable`/`disablesGpu`/`gpuDisabled` in favour of the
  core functions. Every user (`ExportCommand.cpp`, `GpuTestCommand.cpp`, `tests/test_Cli.cpp`)
  switches to them. The CLI's behaviour does not change.
- `src/app/AppSettings.{h,cpp}`: `cpuForcedByEnvironment()` moves here from `MainWindow.cpp` and
  is `gpuDisabledByEnvironment() || ARRAW_PREVIEW_DEVICE == "cpu"` (the deprecated alias, read
  only here). `MainWindow.cpp` calls it.
- `SettingsDialog.cpp:70` names `ARRAW_DISABLE_GPU`; either variable triggers the label.
- The widget suite's `main` (`test_SettingsDialog.cpp:24`) sets `ARRAW_DISABLE_GPU=1` instead of
  the alias. `ScopedEnvironment` in `test_Cli.cpp` moves to `tests/support/ScopedEnvironment.h`.
- README: `ARRAW_DISABLE_GPU` for the app too, with `ARRAW_PREVIEW_DEVICE=cpu` as a deprecated
  app-only alias.
- **Tests:**
  - `tests/test_RenderDevice.cpp` (new, `[render][device]`):
    - "Any value of ARRAW_DISABLE_GPU but empty or 0 turns the GPU off";
    - "ARRAW_PREVIEW_DEVICE does not affect the core switch";
    - "Auto tries a device only where the platform uses the GPU by default and the switch is off";
    - "Cpu never tries a device; Gpu without fallback always does; Gpu with fallback obeys the
      switch".
  - `tests/test_AppSettings.cpp`: "The app's CPU is forced by ARRAW_DISABLE_GPU or by the
    deprecated ARRAW_PREVIEW_DEVICE=cpu" (each set and restored inside the case with the guard).
  - `test_Cli.cpp` `:315` reads the core constant. New: "ARRAW_PREVIEW_DEVICE=cpu does not
    change export's device" (`[cli][gpu]`).
  - `test_SettingsDialog.cpp`: one case per variable for the label, each with the guard.
- Size: about 300 lines. Behaviour change: the app also honours `ARRAW_DISABLE_GPU`.

### A2. `RenderDevice`, `openRenderDevice` and the `Renderer` facade (core; CPU and a fake device)

- `include/RenderDevice.h` (second part): `DeviceProblem`, `RenderDeviceInfo` (backend as a
  string), the abstract `RenderDevice`, `RenderDeviceFactory`, `OpenedDevice`,
  `openRenderDevice`:
  - no factory call when `!triesDevice`; the problem is then `Disabled` (switch, under `Auto` or
    `Gpu` with fallback), `PlatformDefault` (`Auto` on a CPU-default platform) or `None` (`Cpu`);
  - a factory failure is `Unavailable` with the factory's text;
  - a software device without `allowSoftware` is destroyed and `SoftwareRefused` with its name.
- `include/Renderer.h`, `src/core/Renderer.cpp`: `RenderStatus {deviceReady, info, problem}`,
  `RenderOutcome {image, onGpu, problem}`, and `Renderer` with ADR 062 §2–§4:
  - **lazy creation:** `openRenderDevice` runs once, on the first `prepare`/`develop`, on the
    calling thread, which then owns the device. A debug assertion checks later calls;
  - **no wording:** no sentence is built in `Renderer`; problems are `DeviceProblem` values;
  - **`fallBack == false`:** no device makes `prepare` return the problem and `develop` throw
    `std::runtime_error` with the detail; a failing input rethrows;
  - **host first:** `develop` calls `planFor` on the host before the device, so settings that
    cannot be planned throw `std::invalid_argument` and the device is not blamed;
  - **per-input fallback:** a device exception other than `Cancelled` makes this input go to the
    CPU with `InputFailed` (or `LostDuringInput` when `lost()`, after which the device is dropped
    and the standing problem is `Lost`). The observer, when set, is called with the problem and
    the subject before the CPU render;
  - **outcomes:** after a failed creation every outcome carries the standing problem (the app
    repeats it per export, as today); the CLI words it once from `prepare`;
  - **destruction:** the device is destroyed with the `Renderer`, on its thread.
- `tests/support/FakeRenderDevice.h` (new): a device whose `develop` returns the CPU's result,
  throws on request, can be marked lost or software, and counts calls; plus a factory over it.
- **Tests** (`tests/test_Renderer.cpp`, `[render][renderer]`; environments passed explicitly):
  - "Without a factory every render is on the CPU and no device is asked for";
  - "The factory is called once, on first use, not at construction";
  - "openRenderDevice refuses a software device unless allowed, and names it";
  - "The switch and the platform default are reported as different problems";
  - "A device that fails one input falls back for that input only, and the observer hears it";
  - "A lost device is dropped and the rest is on the CPU with Lost";
  - "With fallBack off, a missing device throws and a failing input rethrows";
  - "Settings the plan rejects throw before the device is called";
  - "A cancelled render is not a fallback";
  - "A Cpu policy's outcome has no problem";
  - "The outcome equals develop() on the CPU path".
- Size: about 500 lines, most of it tests. Nothing uses it yet.

### A3. `GpuRenderDevice` in `arraw-gpu`, and the app's policy and factory

- `src/gpu/GpuRenderDevice.{h,cpp}` (new; add to `arraw-gpu` in `CMakeLists.txt`):
  - `GpuRenderDevice final : RenderDevice` owns a `GpuContext`. `develop` is
    `developOnGpu(...).readBack()`, with every device image gone before it returns. `info` maps
    `GpuDeviceInfo` (`backend` through `gpuBackendName`, `software` from
    `GpuDeviceKind::Software`);
  - `gpuDeviceFactory(GpuBackend, std::optional<std::size_t> adapter)` creates without refusing
    software, since the policy decides that;
  - `GpuContext* gpuContextOf(RenderDevice&)` (a `dynamic_cast`) is for the preview.
- `src/app/AppSettings.{h,cpp}`:
  - `appDevicePolicy(const AppSettings&, const DeviceEnvironment&)`: **`Cpu` when
    `cpuForcedByEnvironment()`, when CPU only is set, or when `!gpuByDefault && !settings.gpu`**
    (today's `cpuChosen`); a preferred adapter gives `Gpu` with `fallBack`; otherwise `Auto`;
  - `appDeviceFactory(const AppSettings&)`: the preferred adapter by `findPreferredGpu`, or the
    default backend's default device, through `gpuDeviceFactory`. It does **not** call
    `createHardwareContext`, and keeps "Selected GPU is unavailable: X" as its problem text;
  - `describeForApp(const DeviceProblem&)`: today's app sentences ("Software rasteriser refused:
    X", "GPU device lost", the factory text, and the detail plus " (the device is lost, so the
    rest is exported on the CPU)").
  - `createAppGpuContext` stays until A7 removes its last user.
- **Tests:**
  - `tests/gpu/test_GpuRenderer.cpp` (new, `[gpu][renderer]`):
    - "A renderer on the GPU device equals developOnGpu read back";
    - "The test device is refused as software unless allowed" (skipped on hardware);
    - "gpuContextOf gives the context of a GPU device and null for another".
  - `tests/test_AppSettings.cpp`:
    - "The app's policy follows Settings: CPU only, a preferred adapter, or auto";
    - "The switch keeps the app on the CPU even with a preferred adapter";
    - "A CPU-default platform without an adapter gives Cpu, with no problem";
    - "describeForApp words each problem as the app does today".
- Size: about 350 lines.

### A4. The CLI's device options in one place (no behaviour change)

- `src/cli/DeviceChoice.{h,cpp}`:
  - `DeviceOptions {DeviceChoice choice; GpuBackend backend; bool allowSoftware;}` (private
    header, so `GpuBackend` is allowed);
  - `addDeviceOptions(QCommandLineParser&)`: `--device`, `--gpu-backend`, `--allow-software`
    with today's help texts (`:853`–`:866`);
  - `parseDeviceOptions(parser, err, code) -> std::optional<DeviceOptions>`: the parsing, the
    OpenGL-implies-`gpu` rule and the "cannot be used while ARRAW_DISABLE_GPU is set" usage
    error, moved from `ExportCommand.cpp:1057`–`:1094`;
  - `policyOf(const DeviceOptions&) -> DevicePolicy` and
    `applicationKindFor(const DeviceOptions&, const DeviceEnvironment&) -> ApplicationKind`
    (moved from `runExportCommand`, `:1522`–`:1552`).
- `ExportCommand.cpp` uses them; the private `ExportRequest` is renamed `ExportArguments` and
  holds a `DeviceOptions`.
- **Tests:** every `[cli]` and `[cli][gpu]` case passes unchanged. New in `test_Cli.cpp`:
  "--device maps to the policy the library applies" (auto, cpu, gpu, gpu2, with and without
  `--allow-software`, and OpenGL) and "The application kind follows the device options and the
  switch".
- Size: about 300 lines, mostly moved.

### A5. The CLI exports through `Renderer` (no behaviour change)

- `ExportCommand.cpp`: `cpuOnly`, `createContext`, `developOnDevice` and the fallback block of
  `exportAll` go. A `Renderer` is built from `policyOf(options)`,
  `gpuDeviceFactory(backend, adapter)` and an observer that logs `GpuFallback` with the subject
  and today's text (the lost suffix included).
- `prepare()` runs before the inputs. The CLI words the status: `GpuUsed` with backend and name;
  `GpuFailed` and exit 1 for `--device gpu` without a device; otherwise `GpuFallback` plus
  `CpuUsed`, where `SoftwareRefused` is `describe(GpuSoftwareRefused)` and **both `Disabled`
  and `PlatformDefault` are worded as `GpuDisabled(ARRAW_DISABLE_GPU)`**, keeping today's
  Windows quirk on purpose (a follow-up may word `PlatformDefault` on its own).
- **Tests:** every `[cli]` and `[cli][gpu]` case in `test_Cli.cpp`, and
  `tests/gpu/test_GpuExport.cpp`, pass unchanged, `--log-format json` order included.
- One message changes: under `--device gpu`, once the device is lost, `Renderer` drops it and later inputs fail with the first failure's text rather than with whatever the lost context throws. Exit codes and which inputs fail stay the same.
- Size: about 250 changed lines, net negative.

### A6. `ExportQueue` renders through `Renderer` (no behaviour change)

- `ExportQueue.cpp`: `GpuExport` goes. `run()` owns a `Renderer` local (made, used and destroyed
  on the worker), without an observer. `execute` calls `renderer.develop`. The result's `onGpu`
  comes from the outcome and `fallbackReason` is `describeForApp(outcome.problem)` (empty for
  `None`).
- `ExportQueue(onResult, DevicePolicy, RenderDeviceFactory = {}, LensDatabaseSource = {})`
  replaces `Device` and `AppSettings`. `MainWindow.cpp:227` passes `appDevicePolicy` and
  `appDeviceFactory`; `cpuChosen` goes.
- **Tests:** `test_ExportQueue.cpp` constructs with `DevicePolicy{.preference = Cpu}`
  (mechanical). "Desktop CPU preference overrides automatic export rendering" (`:242`) builds
  its policy with `appDevicePolicy({.cpuOnly = true})`, so it still tests the mapping, and keeps
  `fallbackReason.empty()`. New: "A queue with a failing fake device exports on the CPU and says
  why in the app's words".
- Size: about 250 lines.

### A7. `PreviewRenderer` opens its device through the shared policy (risky: threading)

- `GpuPreview` takes a `DevicePolicy` and a `RenderDeviceFactory`. `create()` calls
  `openRenderDevice` and keeps the `std::unique_ptr<RenderDevice>`; each GPU call reaches the
  context through `gpuContextOf(*device_)` **at the call**, never cached across a drop.
  `reason()` is `describeForApp` of the standing problem, or the per-source reason.
- `dropIfLost` keeps its order: ladders, uploads and source first, then the device. The
  destructor keeps its order too.
- `PreviewRenderer(onResult, DevicePolicy, ProgressCallback, RenderDeviceFactory)` replaces
  `Device`, `AppSettings` and `GpuContextFactory`. `MainWindow.cpp:208` passes the app's policy
  and factory. `createAppGpuContext` is deleted, its tests moved to `appDeviceFactory`.
- `Renderer` gains no preview API.
- **Tests:**
  - `test_PreviewRenderer.cpp` and `tests/gpu/test_GpuPreviewRenderer.cpp` construct with a
    policy and a factory (`makeTestContext` becomes `gpuDeviceFactory(gpuTestBackend(), {})`
    with `allowSoftware`). Their assertions, reason strings included, stay.
  - New in `tests/gpu/test_GpuPreviewRenderer.cpp`: "The preview and an export share the
    policy: a refused software device renders previews on the CPU with the app's reason".
  - New in `test_PreviewRenderer.cpp`: "A lost fake device is dropped after the ladders and the
    previews continue on the CPU" (uses `FakeRenderDevice` where the GPU path allows; otherwise
    in the GPU suite).
- Size: about 300 lines. **Risky:** worker-thread ownership of the device and the order of
  destruction. Use Opus.

### A8. Naming in core, Unicode-safe (no behaviour change on Linux)

- New `include/ExportNaming.h`, `src/core/ExportNaming.cpp`:
  - `suffixOf`, `withSuffix`, `suggestedPath` and `targetPaths`, moved from
    `src/app/ExportPaths.*` (deleted; callers include the public header);
  - names built from path parts (`replace_extension`, `+=` on `path`, `stem()` as a `path`) and
    keys compared as lower-cased `generic_u8string()`, never `.string()`;
  - `numberedPath(path, n)` (`stem_n.ext`), used by `targetPaths`, and `uniquePath(path)` (the
    first of `path`, `stem_2.ext`, `stem_3.ext`, … that does not exist; for generated results).
- `extensionFor` in the CLI becomes `suffixOf`.
- **Tests:**
  - `tests/test_ExportPaths.cpp` becomes `tests/test_ExportNaming.cpp` (`[export][naming]`). The
    cases move unchanged.
  - New: "Names and numbering keep non-ASCII stems intact"; "uniquePath gives the next free
    _N name".
- Size: about 300 lines, mostly moved.

### A9. Collisions and preflight in core

- `include/ExportNaming.h`: `DuplicateNames {Refuse, Number}`, `ExportNaming {folder, format,
  duplicates}`, `CollisionPolicy {Refuse, Overwrite, Skip}`; the CLI's `pathKey`/`sameFileIn` as
  a private helper of `ExportNaming.cpp`.
- New `include/ExportBatch.h` (first part):
  - `SharedPixels {std::shared_ptr<const ImageBuffer> image; DecodeOptions options;}`;
  - `ExportItem {input, document (optional), pixels (optional SharedPixels), destination
    (optional), companions}`;
  - `PreflightEntry {index, destination, state, conflict}`, the state one of `Ready`, `Exists`,
    `IsInput`, `Duplicate`;
  - `preflightExports(items, naming)`: names the files, then checks each destination against
    every input and companion, against the earlier destinations (`Duplicate` under `Refuse`;
    numbered under `Number`), and against the file system. It never writes.
- `MainWindow::exportShotsImpl` builds items and uses `preflightExports` for its "skipped: would
  overwrite a photograph" and "N files already exist" counts. Items carry the shot's companions
  (open question 1). `exportPhotoImpl` keeps its direct `isSameFile`.
- **Tests:**
  - New in `test_ExportNaming.cpp`:
    - "Preflight marks a destination that is an input, or a companion of one";
    - "Preflight marks the second file of a stem under Refuse and numbers it under Number";
    - "Preflight sees an existing file";
    - "Preflight finds a destination that differs from an input only in case on a
      case-insensitive file system" (skipped where the file system is case-sensitive);
    - "Preflight writes nothing".
  - `test_MainWindowExport.cpp` passes unchanged. New there: "Exporting a RAW+JPEG shot as JPEG
    into its folder skips the camera JPEG" (if open question 1 is answered "protect").
- Size: about 450 lines. Behaviour change (if "protect"): the app no longer overwrites a
  companion.

### A10. One photograph's export in core

- `include/ExportBatch.h` (second part) and `src/core/ExportBatch.cpp`:
  - `ExportEdit = std::function<Photo(Photo, DiagnosticLog&)>` (the partial edits);
  - `ExportSpec {request, options, metadata (optional selection), useSidecars, snapshot,
    filter, edit, naming, collisions, lensDatabase}`;
  - `exportSpecOf(const ExportSettings&)`;
  - `ExportStatus {Written, Skipped, FilteredOut, Failed, Cancelled}`;
  - `ExportProblem {None, DestinationExists, DestinationIsInput, DestinationWrittenEarlier,
    SidecarUnreadable, SnapshotMissing, MetadataUnwritable, Other}`;
  - `ExportFileResult {index, input, destination, status, problem, conflict,
    unreadableSnapshots, error, warnings, lensNotices, onGpu, deviceProblem}`.
- `exportPhoto(item, spec, renderer, log, progress)`, in the CLI's order, routing diagnostics as
  the table in "The design in one page" says:
  1. Open: the item's document, or `openDocument(input)` with the sidecar unless `useSidecars`
     is off, or the file's metadata alone.
  2. Snapshot: `withSnapshot`, or `SnapshotMissing` with the count of unreadable snapshots.
  3. An unreadable sidecar is `SidecarUnreadable` (open question 2 for the app).
  4. `spec.edit`.
  5. Lens: `lensCorrectionFor` against `spec.lensDatabase`, only when a correction is on.
  6. Decode: the item's pixels when `decodeOptionsFor(photo)` equals `pixels->options`, else
     `loadImage`.
  7. Develop: `renderer.develop` with the input as subject.
  8. Write: `exportImage` with `ExportMetadata{input, marks, selection, useSidecars}`; a metadata
     write failure is `MetadataUnwritable` with the library's text.
  `Cancelled` gives `Cancelled` and no file. Any other exception gives `Failed` with `what()`.
  It never throws. It checks no collisions: that is the batch's job.
- `LensDatabaseProvider = std::function<const LensDatabase&()>` goes in `LensResolution.h`. The
  app's alias becomes the same type.
- **Tests** (`tests/test_ExportBatch.cpp`, `[export][batch]`):
  - "A photograph opened from its sidecar exports as the sidecar says";
  - "A given document exports its own state, not the sidecar's";
  - "Shared pixels are used only when the decode options match";
  - "The edit runs after the snapshot and before the lens is resolved";
  - "A snapshot that is not there fails with SnapshotMissing and the unreadable count";
  - "An unreadable sidecar fails the file unless sidecars are off";
  - "Lens notices are collected and the file is still written";
  - "Decode warnings are collected but not logged live";
  - "Metadata that cannot be read is a warning; metadata that cannot be written is
    MetadataUnwritable";
  - "A cancelled export writes nothing";
  - "A fake device's failure is a fallback, not a failure, and not a warning".
- Size: about 450 lines. Nothing in the front ends changes yet.

### A11. `runExportBatch` in core (unused)

- `runExportBatch(items, spec, renderer, callbacks, log, progress)` in `ExportBatch.cpp`. It:
  - drops repeated inputs (by path key, first wins);
  - protects every input and companion;
  - for each item in order:
    - applies the marks filter after a sidecar-only read (`FilteredOut`; a read failure is
      `Failed`);
    - names the destination (explicit, or by `spec.naming`) and checks it at the item's turn
      against the inputs, the files *written so far* (`DestinationWrittenEarlier` under
      `Refuse`) and the file system, applying `CollisionPolicy`;
    - calls `exportPhoto`;
  - reports `onProgress(index, count, Progress)` and `onFile(result)` as each file ends;
  - checks cancellation between files, marking the rest `Cancelled`;
  - returns per-file results and counts.
- `cli::passesFilter` moves to core as `passesMarksFilter` (`MarksFilter.h`); `ShotInputs`
  calls it.
- **Tests** (`test_ExportBatch.cpp`):
  - "A batch continues past a failing file and reports each one";
  - "A destination is refused only once an earlier file has really written it";
  - "Skip and Overwrite apply to existing files; Refuse fails them";
  - "A destination that is an input or a companion is refused under every policy";
  - "A filtered-out file is neither opened nor counted as a failure";
  - "A repeated input is exported once";
  - "Progress covers every file in order, and the last report is the end";
  - "Cancelling between files leaves the rest Cancelled and writes nothing more".
- Size: about 450 lines.

### A12. The CLI exports through the batch (no behaviour change; risky)

- `exportAll` keeps:
  - expanding the inputs into items (with companions);
  - building `ExportSpec` (naming `{outputDirectory, format, Refuse}`, `Overwrite` or `Refuse`
    from `--overwrite`);
  - an `ExportEdit` lambda for `applyEdits`, `--demosaic` and `applyLensOptions`;
  - wording each `ExportProblem` in its current sentences ("…; pass --overwrite to replace it",
    "is the input itself…", "would overwrite the export of …", the sidecar and snapshot
    sentences, "; pass --metadata none…"), and logging `Exported`/`InputFailed`/`FilteredOut`/
    `BatchFinished` from `onFile` as today.
- **Tests:** every `test_Cli.cpp` export case passes unchanged, including
  `[cli][export][shots][filter]`, `[cli][sidecar]` and the `--log-format json` order cases, and
  so does `tests/gpu/test_GpuExport.cpp`. No new tests.
- Size: about 350 changed lines, net negative. **Risky:** the CLI's most pinned behaviour. Use
  Opus for the review.

### A13. `ExportQueue` runs batches; `MainWindow` builds them (risky: worker and cancel)

- `ExportQueue`:
  - a job is `{std::vector<ExportItem> items; std::shared_ptr<const ExportSpec> spec;}`;
    `execute` is `runExportBatch` with the worker's `Renderer` and the queue's cancel channel;
  - results go per file as `ExportResult {id, index, …}`, filled from `ExportFileResult`
    (`fallbackReason` through `describeForApp`), plus a per-job progress callback;
  - `cancelQueued` drops queued jobs **and** cancels the running batch between files; the file
    in progress finishes, as today.
- `MainWindow`:
  - `exportPhotoImpl` enqueues a batch of one: the open document, `SharedPixels` when the
    options match, the chosen destination, `CollisionPolicy::Overwrite` (the user confirmed);
  - `exportShotsImpl` enqueues one batch: items without a document, destinations from the
    preflight, `Overwrite` for Replace all and `Skip` for Skip existing;
  - `exportBatches_`/`exportNames_` are keyed by job and file; the nested `ExportBatch` tally is
    renamed `ExportTally`; close-when-idle and the Cancel prompt keep their behaviour.
- **Tests:**
  - `test_ExportQueue.cpp` builds jobs from items (mechanical). The "fromSaved" cases become
    items without a document.
  - New in `test_ExportQueue.cpp`: "A batch job reports each file and shares one spec";
    "Cancelling a running batch finishes the current file and cancels the rest"; "A file that
    appears after preflight is skipped under Skip".
  - `test_MainWindowExport.cpp` passes unchanged.
- Size: about 450 lines. Behaviour change: none for the user beyond open questions 1 and 2 and
  the at-turn existence check under Skip existing. **Risky:** use Opus.

### A14. Docs

- ADR 062 becomes "accepted", and its amendments record any signature changes.
- ADR 017 gets a note that its rules now live in `openRenderDevice`/`Renderer`, and that
  `ARRAW_DISABLE_GPU` governs every front end (the alias is app-only and deprecated).
- `architecture-roadmap.md` (b): the restructuring is done for the CLI and the app; Python GPU
  export is deferred to its own plan. (b) is **not** marked done.
- `docs/development.md`/README: the environment switch.

### Later: Python

Not in this round. A later plan binds `ExportItem`, `ExportSpec` (a `DevelopState` per item
instead of `edit`), `CollisionPolicy`, `DuplicateNames` and `ExportFileResult`, with
`arraw.export_batch(items, spec, *, on_progress=None)` on the CPU first. GPU export then needs
`_arraw` to link `arraw-gpu` and the Qt Gui stack, a `QGuiApplication` on the offscreen or
headless platform, and the wheel-size question answered; the code change is passing a factory.

## Files touched

| Step | Files |
|---|---|
| A1 | `include/RenderDevice.h`, `src/core/RenderDevice.cpp` (new); `src/gpu/GpuContext.{h,cpp}`; `src/cli/Cli.{h,cpp}`, `ExportCommand.cpp`, `GpuTestCommand.cpp`; `src/app/AppSettings.{h,cpp}`, `src/app/ui/MainWindow.cpp`, `SettingsDialog.cpp`; `CMakeLists.txt`; `README.md`; `tests/support/ScopedEnvironment.h`, `tests/test_RenderDevice.cpp` (new), `test_Cli.cpp`, `test_AppSettings.cpp`, `test_SettingsDialog.cpp`, `tests/CMakeLists.txt` |
| A2 | `include/RenderDevice.h`, `src/core/RenderDevice.cpp`, `include/Renderer.h`, `src/core/Renderer.cpp` (new); `CMakeLists.txt`; `tests/support/FakeRenderDevice.h`, `tests/test_Renderer.cpp` (new) |
| A3 | `src/gpu/GpuRenderDevice.{h,cpp}` (new); `src/app/AppSettings.{h,cpp}`; `CMakeLists.txt`; `tests/gpu/test_GpuRenderer.cpp` (new), `tests/test_AppSettings.cpp`, `tests/CMakeLists.txt` |
| A4 | `src/cli/DeviceChoice.{h,cpp}`, `src/cli/ExportCommand.cpp`; `tests/test_Cli.cpp` |
| A5 | `src/cli/ExportCommand.cpp` |
| A6 | `src/app/ExportQueue.{h,cpp}`, `src/app/ui/MainWindow.cpp`; `tests/test_ExportQueue.cpp` |
| A7 | `src/app/PreviewRenderer.{h,cpp}`, `src/app/AppSettings.{h,cpp}`, `src/app/ui/MainWindow.cpp`; `tests/test_PreviewRenderer.cpp`, `tests/gpu/test_GpuPreviewRenderer.cpp`, `tests/test_AppSettings.cpp` |
| A8 | `include/ExportNaming.h`, `src/core/ExportNaming.cpp` (new); `src/app/ExportPaths.{h,cpp}` (deleted); `src/app/ui/MainWindow.cpp`, `ExportDialog.cpp`; `src/cli/ExportCommand.cpp`; `CMakeLists.txt`; `tests/test_ExportNaming.cpp` (renamed), `tests/CMakeLists.txt` |
| A9 | `include/ExportNaming.h`, `src/core/ExportNaming.cpp`, `include/ExportBatch.h` (new); `src/app/ui/MainWindow.cpp`; `src/cli/ExportCommand.cpp`; `tests/test_ExportNaming.cpp`, `tests/test_MainWindowExport.cpp` |
| A10 | `include/ExportBatch.h`, `src/core/ExportBatch.cpp` (new), `include/LensResolution.h`, `src/app/LensSupport.h`; `CMakeLists.txt`; `tests/test_ExportBatch.cpp` (new), `tests/CMakeLists.txt` |
| A11 | `src/core/ExportBatch.cpp`, `include/ExportBatch.h`, `include/MarksFilter.h`, `src/core/MarksFilter.cpp`; `src/cli/ShotInputs.{h,cpp}`; `tests/test_ExportBatch.cpp` |
| A12 | `src/cli/ExportCommand.cpp` |
| A13 | `src/app/ExportQueue.{h,cpp}`, `src/app/ui/MainWindow.{h,cpp}`; `tests/test_ExportQueue.cpp` |
| A14 | `docs/adr/062-…`, `docs/adr/017-…`, `docs/ideas/architecture-roadmap.md`, `README.md`, `docs/development.md` |

## Risks

- **Threads.** A device belongs to the thread that first used it (ADR 015). The queue and the
  preview make theirs on their workers, and the CLI makes its own on the main thread. A debug
  assertion catches misuse, and A7 and A13 are the delicate steps.
- **Order of messages in the CLI.** The observer logs a fallback at the moment the loop logs it
  today, and the batch calls `onFile` where the loop logs `Exported`/`InputFailed`. The
  diagnostics table fixes what goes live. `--log-format json` tests pin the order.
- **Two naming rules** stay, with one numbering style.
- **`dynamic_cast` in `gpuContextOf`.** It is used in one place, by the one caller that renders
  through ladders on the device. It goes away when the facade owns the ladders (roadmap (c)).
- **A wide header.** `ExportBatch.h` gathers several types. They are one concept, and splitting
  them further would scatter it.
- **VRAM.** The app may hold a preview device and an export device, as today. The hook's tool
  runs hold a third only during their export phase (hook plan B7).

## Review resolution (2026-12-19)

Decisions on the review's findings (numbering as in the review):

| # | Finding | Decision |
|---|---|---|
| 1 | One `Renderer` cannot give both front ends their wording | **Accepted.** `DeviceProblem` is structured; the CLI words it with `describe`, the app with `describeForApp`. No sentence is built in core. |
| 2 | `appDevicePolicy` ignores the switch with an adapter | **Accepted.** `appDevicePolicy` returns `Cpu` under the switch (alias included), with no problem; `triesDevice` also refuses `Gpu`+fallback under the switch. Tests in A1/A3. |
| 3 | A1 changes the CLI through the alias | **Accepted (a).** Core reads only `ARRAW_DISABLE_GPU`; the alias is app-only. The widget suite switches to `ARRAW_DISABLE_GPU`; cases use a scoped guard. |
| 4 | Preflight would protect companions in the app | **Accepted as a behaviour change, pending the user** (open question 1). Protection follows `ExportItem::companions`, so the answer only decides whether the app fills them. |
| 5 | Diagnostics routing in `exportPhoto` unspecified | **Accepted.** Table in "The design in one page"; decode warnings collected but not live; device problems never warnings. |
| 6 | Steps too big | **Accepted.** Old A10 is A11 (core) + A12 (CLI); old A7 is A8 (move) + A9 (preflight); hook B3 is B3a + B3b. Old A4 is A4 (options) + A5 (renderer). |
| 7 | A4 extracts too little for B8 | **Accepted.** `DeviceOptions`, parsing, the usage error, `policyOf` and `applicationKindFor` move to `DeviceChoice` in A4. |
| 8 | The app skips the per-file collision check | **Accepted (b).** A queue job is a batch (A13), which also gives cancel between files. |
| 9 | Non-ASCII names on Windows | **Accepted.** A8 builds names from path parts and compares `generic_u8string` keys; the hook's argv is UTF-8 (hook plan B1/B5). |
| 10 | B7's move can overwrite | **Accepted.** Hook plan B7 moves with `QFile::rename` (refuses an existing target) and retries the next number. |
| 11 | `pto_gen` field of view on RAW frames | **Accepted.** Frames carry `FocalLengthIn35mmFilm` when the source lacks it and Arraw knows it (hook plan B4b); B11 tests a DNG-derived frame. |
| 12 | Frames bake the default base look | **Asked** (open question 3). |
| 13 | A6 uses `Renderer` only as a device holder | **Accepted.** The preview calls `openRenderDevice`; `Renderer` has no `device()`/`deviceFailed()`. A7 keeps the drop order and never caches the context. |
| 14 | `RenderDeviceInfo::backend` | **Accepted.** A string. |
| 15 | `prepare()` and the Windows notice | **Accepted: kept on purpose.** `PlatformDefault` is distinct in core; A5 words it as today; a follow-up may change the sentence. Every outcome after a failed creation carries the problem. |
| 16 | Two numbering styles | **Accepted.** One style, `_N`, via `numberedPath`; `CollisionPolicy::Unique` dropped; the hook calls `uniquePath`. |
| 17 | `ExportItem` decode options; snapshot count | **Accepted.** `SharedPixels {image, options}`; `ExportFileResult::unreadableSnapshots`. |
| 18 | Preflight for the single export | **Accepted.** `exportPhotoImpl` keeps its `isSameFile`. |
| 19 | Python and the roadmap text | **Accepted.** Python (CPU binding included) is deferred; A14 does not mark (b) done. |
| 20 | A third GPU device | **Accepted, decided without the user:** a tool run makes its `Renderer` for the export phase only and destroys it before the first tool step (hook plan B7/B9). |
| 21 | File:line refs | **Accepted** where the review was right (`GpuContext.h:256`–`:285`, `isListedFolderName`, `test_ExportQueue.cpp:242`, `createHardwareContext` in A3). `cpuForcedByEnvironment`/`cpuChosen` are at `MainWindow.cpp:141`/`:150`, as the plan said. |
| Orch. | B1–B6 independent; B11 off-container; A1 risky | **Accepted.** Marked in both plans. |

Open questions resolved by the architect, with no behaviour change: the alias stays (app-only,
deprecated); the CLI keeps refusing duplicate stems beside the app's numbering.

## Open questions — answered (user, 2026-12-19)

1. **Companions in the app:** protected. A destination that is a companion of an input is
   skipped as "would overwrite a photograph", under every collision policy.
2. **Unreadable sidecar in the app:** fails the file everywhere, as the CLI does.
3. **Base look of the hook's frames:** the `linear` base look (see the hook plan).
