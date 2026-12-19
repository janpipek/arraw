# Review: export batch and external-tools hook implementation (claude-opus-5-5, 2026-12-19)

## A1 — One environment switch and the device policy in core (round 1)

Scope: `git diff HEAD` plus the untracked `include/RenderDevice.h`, `src/core/RenderDevice.cpp`,
`tests/support/ScopedEnvironment.h` and `tests/test_RenderDevice.cpp`. I checked them against plan step A1,
ADR 062 §"environment" and the step entry. `clang-format` is not installed in this environment,
so I did not run `just format-check`.

Verdict: **acceptable, nothing blocking.** The CLI's behaviour is unchanged, which is the part of the step most
likely to break: the usage-error text, the `GpuFallback(GpuDisabled(ARRAW_DISABLE_GPU))` wording
and the application-kind choice are all the same, and the CLI never reads the alias. The app
picks up `ARRAW_DISABLE_GPU`, and that is the only behaviour change. `triesDevice` matches the sketch
in the plan and in the ADR exactly.

### Findings, most severe first

1. **Low, a deviation from the acceptance text.** One `[cli][gpu]` case was removed from
   `test_Cli.cpp`: "Any value of ARRAW_DISABLE_GPU but empty or 0 turns the GPU off". It moved
   to `test_RenderDevice.cpp` as `[render][device]`. The acceptance says "all existing [cli][gpu] cases unchanged", and
   the plan says "`test_Cli.cpp :315` reads the core constant", which implies the case stays.
   Nothing is lost: the new case covers the same values and adds the process read. But a run
   filtered on `[cli][gpu]` now skips the parsing rule. Options: (a) accept the move and note it,
   (b) put back a one-line `[cli][gpu]` case that checks `disablesGpu` via the core function.

2. **Low, a semantic gap (not introduced here, but now more visible).** ADR 017 defines
   `ARRAW_DISABLE_GPU` as "keep the graphics stack out of this process". The app now obeys the
   switch, but `SettingsDialog` (`SettingsDialog.cpp:39`) still calls
   `listGpuAdapters(defaultGpuBackend())` while the switch is set. That creates a Vulkan or D3D
   instance. With the alias, the behaviour was the same, so A1 does not regress anything. Still,
   the README now says the switch works "as it does for the command line", which promises more
   than the app does. Options: (a) skip enumeration in the dialog when `cpuForcedByEnvironment()`
   (show the override label only), (b) reword the README to "forces the CPU for previews and
   exports", (c) leave it for A3/A9 and record it there.

3. **Low, stale comments.** `tests/test_MainWindowMasks.cpp:713` and `:1720` still say
   "ARRAW_PREVIEW_DEVICE=cpu keeps the GPU out of it". The widget suite's `main` now sets
   `ARRAW_DISABLE_GPU=1`. They should name the switch. This file is not in the step's list, but the
   comments are now wrong.

4. **Low, weak test coverage.** No test covers the case where both variables are set. In that
   case `SettingsDialog` names `ARRAW_DISABLE_GPU` (by design, per the code comment). One extra
   assertion would cover the deliberate choice. `MainWindow::cpuChosen` (the actual behaviour
   change) is still in an anonymous namespace and tested only through `cpuForcedByEnvironment`.
   That is acceptable, because A3 replaces it with `appDevicePolicy` and its test table.

5. **Nit, include hygiene.** `MainWindow.cpp` lost its only `std::getenv`. Check whether
   `<cstdlib>` (`:106`) is still needed: the remaining `std::abs` on a double comes from `<cmath>`.

6. **Nit, a default that can mislead.** `DeviceEnvironment::gpuByDefault` defaults to `true`, so a
   value-initialised environment is wrong on Windows. This is as the plan sketched, and tests rely
   on it. Production callers must use `currentDeviceEnvironment()`. A one-line note in the brief
   ("the default is for tests; read the process with currentDeviceEnvironment") would prevent
   misuse in A2–A4.

### Checked and fine
- Include spelling and groups in every touched file: own header, `"support/..."`, `<RenderDevice.h>`,
  Qt, Catch2, std. Everything is in namespace `arraw` / `arraw::app` / `arraw::test`. Doxygen briefs
  use nouns for types and fields and verbs for functions.
- `RenderDevice.h` has no includes and needs none. Core already links Qt6::Core, so `qgetenv` in
  `src/core` adds no dependency.
- `ScopedEnvironment` moved as-is (non-copyable, restores the previous value or unset state). It only
  stores `const char*` names, and every caller passes literals or `constexpr` arrays, so there is no
  lifetime issue.
- No threading concerns: `qgetenv` is thread-safe, and nothing new runs on a worker in A1.
- `DevicePolicy::allowSoftware`, `currentDeviceEnvironment` and `triesDevice` have no production
  caller yet. The plan calls for this (A2–A4 consume them), so it is not over-engineering.
- The new CLI case "ARRAW_PREVIEW_DEVICE=cpu does not change export's device" checks both `auto`
  (application kind follows `gpuUsedByDefault`) and `gpu` (no usage error, device requested). Good.

## A2 — RenderDevice, openRenderDevice and the Renderer facade (core) (round 1)

Scope: `git diff HEAD` (`CMakeLists.txt`, `include/RenderDevice.h`, `src/core/RenderDevice.cpp`,
`tests/CMakeLists.txt`) plus the untracked `include/Renderer.h`, `src/core/Renderer.cpp`,
`tests/support/FakeRenderDevice.h` and `tests/test_Renderer.cpp`. I checked them against plan step A2,
ADR 062 §1–§4 and the step entry. The answered open questions do not affect A2.

Verdict: **acceptable once findings 1–3 are dealt with or knowingly accepted.** The shape matches the ADR.
No GPU type appears in a public header, and no sentence is built in core. The code plans on the host first,
lets `Cancelled` through (it is caught before `std::exception`, which matters because `Cancelled` derives
from `std::runtime_error`), falls back per input, and calls the observer before the CPU render. The test
list matches the plan exactly. The factory is called lazily and at most once.

### Findings, most severe first

1. **Medium, correctness: a lost device is not dropped when `fallBack` is false.** In
   `Renderer::develop` (`Renderer.cpp`, the `catch (const std::exception&)` block), `if (!policy_.fallBack) throw;`
   runs before the `device_->lost()` check. Under `--device gpu`, the input that loses the device
   fails, which is correct. But `device_` is kept, and every later input calls `develop` on a lost
   `GpuContext`. ADR 062 §2 says "a lost device is dropped for good". The device should be
   dropped, and the standing problem set to `Lost`, before the rethrow. Later inputs would then throw
   `missing()` with the detail instead of touching the device. No test covers lost + `fallBack` false.
   Options: (a) move the `lost()` check above the rethrow, and add a test; (b) keep the current
   behaviour, document it, and rely on the device to throw again cheaply (not advisable for real
   Vulkan/D3D loss).

2. **Medium, correctness: `opened_` is set before `openRenderDevice` can throw, which leaves a silent
   CPU renderer.** `openRenderDevice` catches only `std::exception` from the factory, and does not
   guard `device->info()`. If either throws something else (a non-`std` exception from a driver
   wrapper, or `info()` throwing), `ensureOpened` has already set `opened_ = true`, and
   `device_`/`standing_` stay empty. The first call throws. **Every later call then renders on the CPU
   with `problem == None`, even under a strict `Gpu`/`fallBack == false` policy.** This is the case
   the strict policy exists to prevent. Options: (a) set `opened_` only after a successful
   `openRenderDevice`, so the next call retries (note that the factory may then be called twice); (b) in
   `openRenderDevice`, add `catch (...)` that sets `Unavailable` with the detail "unknown error", and wrap
   `info()` the same way. (b) keeps "factory at most once" and is the smaller change.

3. **Medium, semantics: "without a factory, the CPU alone" reports `Unavailable`.** The `Renderer`
   brief, and ADR 062 §1, say that a `Renderer` without a factory "is the CPU alone, which is all core
   needs". Yet `Renderer({}, {}, gpuPlatform)`, and the default `Renderer()` on Linux, gives
   `Unavailable` with an **empty detail** as the standing problem of every outcome. The first test
   is named "…and no device is asked for", but it asserts `Unavailable`. A CPU-only front end (later
   Python, or a core-only tool) that words outcome problems will print "GPU unavailable: " on every
   file. A3–A6 will pass a factory, so nothing breaks yet, but the contract is ambiguous before
   anyone depends on it. Options: (a) treat an empty factory as `None` under `Auto`, keep
   `Unavailable` only when `Gpu` was asked for, and rename/adjust the test; (b) keep the current
   behaviour, fix the `Renderer` brief and the test name to say so, and give a non-empty detail
   (e.g. "no render device factory"); (c) make the empty-factory rule explicit only in
   `openRenderDevice`, and have `Renderer` map it to a `Cpu` policy.

4. **Low, lifetime: the destructor does not check the thread.** The step says "the device is destroyed with
   the `Renderer`, on its thread", and the class brief says "a debug build asserts it". Only
   `ensureOpened` asserts; `~Renderer() = default` does not. Destruction on the wrong thread is the
   ADR 015 hazard the A6/A7 worker changes are most likely to hit. Option: put
   `assert(!device_ || owner_ == std::this_thread::get_id());` in `~Renderer`.

5. **Low, edge case: `Auto` (or a disabled `Gpu`) with `fallBack == false` throws "no render
   device".** `missing()` uses `standing_.detail`, which is empty for `Disabled` and
   `PlatformDefault`, so the exception text is generic and the kind is lost. Front ends never build
   such a policy today (A4 maps only `--device gpu` to `fallBack = false`), so this is only a robustness
   point. Options: (a) document that `fallBack == false` is meant for `Gpu` only; (b) put the kind in
   the message; (c) a custom exception that carries the `DeviceProblem`. That would also let the CLI word
   the strict-mode failure from the value rather than from `what()`, in the spirit of "problems are values".

6. **Low, weak tests.**
   - No test covers a lost device under `fallBack == false` (finding 1), or a factory that throws a
     non-`std` exception (finding 2).
   - The lost-device test does not assert `renderer.prepare().problem` equals
     `{Lost, "fake device failure"}`. It only asserts `deviceReady` is false.
   - No test shows that a standing problem (failed factory) does **not** call the observer. The
     failed-factory case has no observer attached. The plan implies the observer is for
     fallbacks only, and the app will rely on that to avoid a notice per file.
   - No test covers a factory that returns null without setting the reason (detail empty is
     acceptable, but should be pinned down).

7. **Low, robustness: the CPU fallback runs inside the `catch` handler.** `arraw::develop`
   and the observer run while the device's exception is still active. This is correct C++, but a
   full CPU develop (seconds, possibly throwing `Cancelled` itself) inside a handler is
   unusual and harder to read. Option: record the problem in the handler, and render after the
   `try`/`catch`. `device_->lost()` is also called inside the handler and is not `noexcept`. If it
   throws, the original failure is lost.

8. **Nit, cost: double planning.** `(void)planFor(...)` builds a full `ProcessingPlan`, which both
   `develop` paths then build again. The plan asks for this, and the cost is small next to a render,
   so this is a note only. An option for later: an overload of the device/CPU develop that takes the plan.

9. **Nit, style.**
   - `test_Renderer.cpp`, last case: `/// The fake's develop is the CPU's…` is a Doxygen comment
     on a statement. Use `//`.
   - `FakeDeviceControl::factoryProblem` has no `///<` brief; the other fields have one.
   - `FakeRenderDevice`'s overrides have no briefs. That is acceptable for overrides in a test helper.
   - `Renderer.h` includes `<thread>` in a public header only for `std::thread::id`. This is
     acceptable, but every includer pays for it.
   - The includes otherwise follow CLAUDE.md: own header in quotes, `"ProcessingPlan.h"` private, public
     arraw headers in angle brackets, and groups in order. Everything is in the `arraw` namespace.

10. **No over-engineering found.** `OpenedDevice`, `RenderStatus` and `RenderOutcome` are plain
    aggregates. There is one virtual interface and no templates. Nothing uses the code yet, as the step says.

## A2 — RenderDevice, openRenderDevice and the Renderer facade (core) (round 2)

Scope: the same files as round 1 (`git diff HEAD` plus the untracked `include/Renderer.h`, `src/core/Renderer.cpp`,
`tests/support/FakeRenderDevice.h` and `tests/test_Renderer.cpp`), re-checked against plan step A2, ADR 062 and
the round-1 findings. The answered open questions still do not touch A2. I did not run `just format-check`
(clang-format was not available in round 1).

Verdict: **acceptable; nothing blocking.** Every round-1 finding of medium severity is fixed:

- A lost device is dropped before the strict rethrow. The new test "A strict policy drops a lost device for good"
  covers it, including `destroyed == 1` and `prepare()` reporting `Lost`.
- `openRenderDevice` now catches `...` from the factory and guards `info()`, so `opened_` can no longer leave a
  silent CPU renderer. "A factory that throws a non-std value is Unavailable, every time" pins this down, and
  `calls == 2` proves the factory runs at most once per renderer.
- Without a factory, `Auto` gives `None` and `Gpu` gives `Unavailable("no render device factory")`. Both are documented
  on `openRenderDevice` and tested.

The low findings are also dealt with:

- `~Renderer` asserts the thread.
- The `fallBack == false` scope is documented in the class brief.
- The CPU fallback and the observer now run after the `catch`.
- `lost()` is guarded.
- Tests now cover a standing problem being silent to the observer, a factory returning null with no reason, and a lost
  device under strict mode.
- The style nits are fixed.

### Findings, most severe first

1. **Low, consistency: a non-`std` exception from `RenderDevice::develop` escapes without fallback or a lost check.**
   `openRenderDevice` now treats anything thrown, `std` or not, as `Unavailable`. `Renderer::develop` catches only
   `Cancelled` and `std::exception`. A driver wrapper that throws something else fails the input under `Auto`, which
   should have fallen back, and `device_` is kept without asking `lost()`. Options:
   (a) add `catch (...)` with `InputFailed("unknown error")`, the same lost check, and `throw;` when strict;
   (b) document on `RenderDevice::develop` that a device must throw only `std::exception`s. A3's `GpuRenderDevice` can
   guarantee that.

2. **Low, robustness: `prepare()` calls `device_->info()` unguarded.** `openRenderDevice` guards `info()` at creation,
   and `develop` guards `lost()`, but `prepare()` does not guard `info()`. If it throws, the exception reaches the
   CLI's one-time status line. Options: (a) cache the `RenderDeviceInfo` that `openRenderDevice` already read (for
   example, add an `info` field to `OpenedDevice`, or store it in `Renderer`). Then `prepare()` never calls the
   device, which is simpler too. (b) wrap the call in try/catch.

3. **Low, documentation: the `@throws` on `Renderer::develop` is inaccurate for the strict rethrow.** It says
   `std::runtime_error` "...or the device fails the input (what it threw)". The code does `throw;`, so the
   caller gets the device's original exception type, which can be any `std::exception` (for example
   `std::bad_alloc`), not necessarily `std::runtime_error`. A4's CLI will catch based on this. Options: (a) reword it to
   "rethrows what the device threw"; (b) wrap it in `std::runtime_error(problem.detail)` so the documented type holds.

4. **Low, undocumented: a throwing observer skips the CPU render.** If `observer_` throws, the input fails with
   the observer's exception and no outcome is returned, even though the device problem had been handled. The
   app's observer (A6) will post a notice, which should not throw, but the contract does not say so.
   Option: one line on `ProblemObserver` ("must not throw; what it throws fails the input"), or call it inside
   try/catch and ignore failures.

5. **Low, weak test: the lost-device test with fallback does not check the drop itself.** "A lost device is dropped
   and the rest is on the CPU with Lost" asserts `developed == 1` and `!prepare().deviceReady`. It does not assert
   `control.destroyed == 1`, or that `prepare().problem == {Lost, "fake device failure"}`. The strict variant does both.
   Two lines would close this. There is also no test for `info()` or `lost()` throwing. These paths are guarded
   now, but nothing exercises them. The fake could gain `throwOnInfo` and `throwOnLost` switches.

6. **Nit, header weight: `RenderDevice.h` now pulls in `Develop.h`, `DevelopState.h`, `LensCorrection.h` and
   `Progress.h`.** A1 made it a light policy header. `AppSettings.cpp`, `SettingsDialog.cpp`, `ExportCommand.cpp`,
   `GpuTestCommand.cpp`, `MainWindow.cpp` and their tests include it only for `DevicePolicy`, and now also get
   the develop/checkpoint headers. This is harmless today. Options: (a) accept it; (b) forward-declare `ImageBuffer`,
   `DevelopState`, `LensCorrection` and `ProgressChannel`. `RenderRequest` is a nested/struct type from `Develop.h`, so
   that header would still be needed unless the interface moves into its own header. That would be a deviation from
   the plan's "second part of `RenderDevice.h`".

7. **Nit, threading: the first call to `ensureOpened` is not race-safe on a CPU-only renderer.** Without a device,
   the brief allows use from any thread. But two threads making the first call at once both write `opened_`,
   `owner_` and `standing_`. No caller does that (A6/A7 make one renderer per worker), so a phrase in the brief such as
   "not safe for concurrent use" is enough.

8. **Nit, test style.**
   - `test_Renderer.cpp`, the "switch and platform default" case: the throwing lambda has an unreachable
     `return std::unique_ptr<RenderDevice>();` after the `throw`. Give the lambda an explicit
     `-> std::unique_ptr<RenderDevice>` return type, as the non-std case does, and drop the return.
   - `Heard`'s members have no `///<` briefs. This is acceptable in a test, but `FakeDeviceControl` has them.

9. **Carried over, nit: double planning** (round 1, finding 8). This is unchanged, and acceptable as the plan asks for it.

No over-engineering. The includes follow CLAUDE.md, everything is in `arraw` (and `arraw::test` for the fake),
and the Doxygen briefs use the right forms. The test list contains all eleven plan names, plus six
regression cases for the round-1 findings.

## A3 — GpuRenderDevice in arraw-gpu, and the app's policy, factory and wording (round 1)

Scope: the uncommitted `git diff HEAD` plus the untracked `src/gpu/GpuRenderDevice.{h,cpp}` and
`tests/gpu/test_GpuRenderer.cpp`. Checked against export-batch plan A3, its review resolution (#2, #3, #13, #21)
and ADR 062. The answered open questions do not affect this step.

### Findings, most severe first

1. **Medium, missing test: nothing runs a `Renderer` on a real `GpuRenderDevice`.** The plan names the first GPU
   case "A renderer on the GPU device equals developOnGpu read back". The implementation is "A GPU render device
   equals developOnGpu read back", and it calls `device->develop` directly. The facade (host planning first, then
   `RenderDevice::develop`; `prepare().deviceReady`; `Cancelled` passing through `GpuRenderDevice` untouched) is
   tested only with A2's fakes. A6 and A7 will be the first to combine the two, in the delicate threaded steps.
   Fix: add (or rename to) a case that builds
   `Renderer({.preference = Gpu, .fallBack = false, .allowSoftware = true}, gpuDeviceFactory(gpuTestBackend()), {false, true})`,
   asserts `prepare()` reports the device, and compares `develop(...)` with `developOnGpu(...).readBack()`. A
   cancelled-progress case on the same renderer would also pin that `Cancelled` is not turned into `InputFailed`.

2. **Low, weak test: `appDeviceFactory` is never called with a preference.** The plan keeps "Selected GPU is
   unavailable: X" as the factory's own text. The test checks that sentence only through `describeForApp`, on a string
   the test writes itself. Neither the factory's lookup by `findPreferredGpu` nor the default-device path ever runs:
   the only call is under a `Cpu` policy, where `openRenderDevice` never invokes the factory.
   Options: (a) a `[gpu]` case where `appDeviceFactory({.gpu = GpuAdapterInfo{.name = "no such GPU", ...}})(problem)`
   returns null and `problem == "Selected GPU is unavailable: no such GPU"`, plus `appDeviceFactory({})` giving a device
   on `defaultGpuBackend()`; (b) the same in the non-GPU suite, but only if `listGpuAdapters` is known to be safe on a
   machine without a device (unverified).

3. **Low, behaviour change (traces): the default-device path lost its `gpu.select-device` span.**
   `createAppGpuContext` timed the whole selection, `createHardwareContext` included. `appDeviceFactory({})` returns
   `gpuDeviceFactory(defaultGpuBackend())` as is, so once A6 and A7 switch over, `--trace` output has no device-creation
   span for the common case. No test pins span names.
   Options: (a) wrap the default factory in a lambda that opens the same span; (b) put a span (for example
   `gpu.create-device`) inside `gpuDeviceFactory`, which also covers the CLI; (c) accept it and note it in A6.

4. **Low, wording: the `Disabled` and `PlatformDefault` sentences are new, not "today's".** "GPU disabled by the
   environment" and "CPU is the default on this platform" appear nowhere in the app today, and no test covers them.
   `appDevicePolicy` returns `Cpu` (no problem) in both situations. So they are reachable only if a `Renderer` gets a
   `DeviceEnvironment` different from the one given to `appDevicePolicy`, which would be a caller bug.
   Options: (a) return `{}` for both, which matches "no problem is reported" in `appDevicePolicy`'s brief;
   (b) keep the sentences, test them, and say in the brief that the app never sees them.

5. **Nit, duplication: the alias test is written twice.** `appDevicePolicy` repeats
   `qgetenv(previewDeviceVariable) == "cpu"` from `cpuForcedByEnvironment`. A file-local `aliasForcesCpu()` used by
   both would keep the two from drifting. That `appDevicePolicy` still reads the process for the alias, while
   `DeviceEnvironment` exists so that tests need not, follows resolution #3 (the alias is app-only). The tests guard it
   with `ScopedEnvironment` correctly.

6. **Nit, Doxygen.**
   - `GpuRenderDevice::develop` has a brief, but no `@param`/`@return`/`@throws`, while `info` and `lost` have
     `@return`. Either add them or use `/// @copydoc RenderDevice::develop` plus the one GPU-specific sentence.
   - `StubDevice`'s overrides have no briefs. This is acceptable in a test.
   - The `GpuRenderDevice` brief says "The one implementation of ::arraw::RenderDevice". That is true of production
     code only (the tests have two more). "The GPU implementation" would be exact.

### Checked and fine

- **Policy parity with today's app.** `cpuChosen` (`MainWindow.cpp:142`) plus `cpuOnly` (handled in the
  `ExportQueue`/`PreviewRenderer` constructors) equals `appDevicePolicy`'s `Cpu` cases. With an adapter it gives `Gpu` +
  fallback, and otherwise `Auto`. `allowSoftware` is always false. Resolution #2 holds: the switch and the alias win
  over an adapter, and the tests cover both. The `Cpu` policy gives no problem, so A6's "Desktop CPU preference…" can
  keep `fallbackReason.empty()`.
- **Wording.** `SoftwareRefused` carries `info.name` (`RenderDevice.cpp:100`), so "Software rasteriser refused: " +
  detail equals `createHardwareContext`'s sentence. `Lost` ignores its detail and gives "GPU device lost".
  `LostDuringInput` appends today's suffix. `Unavailable`/`InputFailed` pass the text through. This matches
  `GpuExport` in `ExportQueue.cpp:50`–`:69`.
- `appDeviceFactory` does not call `createHardwareContext`. It captures the adapter by value and resolves it when
  called (on the worker). The outer try/catch is needed because `listGpuAdapters` can throw.
  `findPreferredGpu` still skips software adapters. `createAppGpuContext` is unchanged, as the plan wants it to be
  until A7.
- **`GpuRenderDevice::develop`.** The temporary `RenderCheckpoint` dies at the end of the full expression, after
  `readBack()` has built the result, so no device image outlives the call. `progress` is forwarded. `info` maps the
  backend through `gpuBackendName`, and `software` from `GpuDeviceKind::Software`. The constructor rejects null.
  `gpuContextOf` is the single `dynamic_cast` the plan accepts (Risks).
- **Software test.** "The test device is refused as software unless allowed" skips on hardware and covers both
  outcomes. `gpuContextOf` is tested for both kinds of device.
- **Style.** Includes are quoted or angled and grouped per CLAUDE.md, everything is in `arraw`/`arraw::app`, and the
  briefs use the right forms. The CMake additions are in the right targets. No GPU type reaches a public header, and
  there is no over-engineering. The size is in line with the plan's estimate.

## A3 — GpuRenderDevice in arraw-gpu, and the app's policy, factory and wording (round 2)

Scope: the same uncommitted diff plus the untracked `src/gpu/GpuRenderDevice.{h,cpp}` and
`tests/gpu/test_GpuRenderer.cpp`, after the round 1 fixes. Checked against export-batch plan A3, ADR 062 and the step
entry. The answered open questions do not affect this step.

### Round 1 resolution

- #1 (no `Renderer` on a real device): fixed. "A renderer on the GPU device equals developOnGpu read back" and a
  cancellation case were added.
- #2 (factory never called with a preference): fixed. A `[gpu][app]` case covers a missing adapter and the default device.
- #3 (lost `gpu.select-device` span): fixed. The span now opens inside the factory lambda, so both paths are timed, on
  the thread that creates the device.
- #4 (`Disabled`/`PlatformDefault` sentences): option (b). They are tested, and the brief says the app never sees them.
- #5 (alias duplicated): fixed with the file-local `aliasForcesCpu()`.
- #6 (Doxygen): fixed. `develop` has `@param`/`@return`, and the class brief says "The GPU implementation".

### Findings, most severe first

1. **Low, test portability: the missing-adapter section fails rather than skips when the default backend cannot
   enumerate.** `(void)gpuContext()` proves only that `gpuTestBackend()` works. `appDeviceFactory` always uses
   `defaultGpuBackend()` (Vulkan on Linux). In the configuration documented in `tools/sandbox/README.md`
   (`ARRAW_TEST_GPU_BACKEND=opengl` under xvfb), `listGpuAdapters(Vulkan)` throws "no Vulkan instance could be
   created…" (`GpuContext.cpp:119`) or "this Qt was built without Vulkan…" (`:130`). `problem` then holds that text,
   and `REQUIRE(problem == "Selected GPU is unavailable: …")` fails. The "No preference" section already skips.
   Options: (a) at the top of the case, call `listGpuAdapters(defaultGpuBackend())` in a try block and `SKIP` if it
   throws; (b) skip the section unless `gpuTestBackend() == defaultGpuBackend()`; (c) move the adapter lookup behind
   an injectable backend parameter. Not recommended: it is over-engineering for one test.

2. **Low, weak test: the cancellation case cannot tell "passed through" from "fell back".** "A renderer with a
   cancelled channel throws Cancelled, not InputFailed" uses `.fallBack = true`. Suppose `Renderer` lost its
   `catch (const Cancelled&) { throw; }`. Cancelled would then be caught as `InputFailed`, `lost()` is false, the
   renderer falls back to `arraw::develop` with the same cancelled channel, and that throws `Cancelled` too. The
   assertion still holds. The case also never checks that a device was opened, so with no device it exercises only
   the CPU path. Fix: pass an observer that fails (or counts) when called, and `REQUIRE(renderer.prepare().deviceReady)`
   before `develop`. After the throw, `REQUIRE(renderer.prepare().deviceReady)` again, to show the device was not dropped.

3. **Nit, overlap between the two equality cases.** "A GPU render device equals developOnGpu read back" and "A
   renderer on the GPU device…" compare the same image against the same reference. The first adds only
   `info().name`/`lost()` checks. They could be merged into the renderer case, keeping the `info` assertions. Keeping
   both is harmless.

4. **Nit, test name.** "describeForApp words each problem as the app does today" also checks the two new sentences
   (`Disabled`, `PlatformDefault`) that are not today's. Something like "describeForApp words each problem for the
   app" is accurate.

5. **Nit, includes and Doxygen.**
   - `test_GpuRenderer.cpp` uses `ProgressChannel` and `Cancelled` but reaches `<Progress.h>` only transitively.
     Add it.
   - `GpuRenderDevice::develop` documents no `@throws`. `Cancelled` from the channel and `std::runtime_error` from the
     device are what `Renderer` relies on, so a `@throws` line would make the contract explicit.
   - `StubDevice`'s overrides still have no briefs. This is acceptable in a test.

### Checked and fine

- **Policy.** `appDevicePolicy` equals `cpuChosen` (`MainWindow.cpp:142`) plus `cpuOnly`. The switch is read from
  `environment.gpuDisabled` and the alias from the process (resolution #3). An adapter gives `Gpu` + fallback even on
  a CPU-default platform, as `cpuChosen` does today. `allowSoftware` is always false. Every branch is tested, and
  `ScopedEnvironment` guards the alias.
- **Factory.** It captures only `std::optional<GpuAdapterInfo>` by value, so nothing dangles when it runs on a worker.
  The adapter is resolved when the factory is called. Software is no longer refused in the factory. `openRenderDevice`
  now refuses it with the same detail (`info.name`), so "Software rasteriser refused: NAME" is unchanged. The outer
  try/catch covers `listGpuAdapters`, and `gpuDeviceFactory` catches its own errors. `createAppGpuContext` is
  untouched until A7.
- **`GpuRenderDevice`.** The temporary checkpoint dies after `readBack()`, so no device image outlives `develop`.
  `progress` is forwarded. `info`/`lost` delegate. A null context is rejected. `gpuContextOf` is the single
  `dynamic_cast`, and both of its outcomes are tested.
- **Wording.** It matches `GpuExport` (`ExportQueue.cpp`) for `Unavailable`, `InputFailed`, `SoftwareRefused`,
  `LostDuringInput` and `Lost`.
- **Style and build.** Quotes and angle brackets are used correctly, and the include groups are in order. The code is
  in `arraw`/`arraw::app`, and the briefs use the right forms. No GPU type reaches a public header. The new sources
  are in `arraw-gpu` and `arraw-gpu-tests`, and that target already links `arraw-app-core`. There is no
  over-engineering.

## A3 — GpuRenderDevice in arraw-gpu, and the app's policy, factory and wording (round 3)

Scope: the same uncommitted diff plus the untracked `src/gpu/GpuRenderDevice.{h,cpp}` and
`tests/gpu/test_GpuRenderer.cpp`, after the round 2 fixes. Checked against export-batch plan A3, ADR 062 and the step
entry. The answered open questions (both plans) do not affect this step.

### Round 2 resolution

- #1 (missing-adapter section fails without the default backend): fixed with option (a). The section calls
  `listGpuAdapters(defaultGpuBackend())` in a try block and skips if it throws.
- #2 (cancellation case cannot tell pass-through from fallback): fixed. The renderer has an observer that records any
  call, `prepare().deviceReady` is required before and after, and `REQUIRE_FALSE(observed)`. `Cancelled` derives from
  `std::runtime_error`, so without `Renderer`'s `catch (const Cancelled&) { throw; }` the observer would fire and the
  case would now fail.
- #3 (two overlapping equality cases): both kept. This is harmless.
- #4 (test name): kept as the plan spells it. This is acceptable.
- #5 (includes, Doxygen): `<Progress.h>` added. `@throws` on `GpuRenderDevice::develop` is still missing (see below).

### Findings, most severe first

No correctness, threading or lifetime issues found. Only nits remain:

1. **Nit, Doxygen: `GpuRenderDevice::develop` still documents no `@throws`.** `Renderer` relies on exactly two kinds of
   exception from it: `Cancelled` (passed through) and any other `std::exception` (`InputFailed` or `LostDuringInput`).
   Fix: add `/// @throws Cancelled if @p progress is cancelled.` and `/// @throws std::runtime_error if the device fails.`
2. **Nit, include: `test_GpuRenderer.cpp` names `std::string_view` (the observer's signature) without
   `<string_view>`.** It currently comes in transitively through `<Renderer.h>`. Add it to the std group.
3. **Nit, over-skipping: `(void)gpuContext()` at the top of "The app's factory reports a missing preferred GPU…"**
   skips both sections when the *test* backend fails, although the sections depend only on the *default* backend.
   This is harmless, because the per-section guards are the ones that matter. Dropping the line would let the
   missing-adapter check run on more machines. Optional.

### Checked and fine

- **Policy.** `appDevicePolicy` reads the switch from `environment.gpuDisabled` and the alias through the shared
  `aliasForcesCpu()` (resolution #3). It gives `Cpu`, with no problem, for the switch, the alias, CPU only, and
  `!gpuByDefault && !gpu`. An adapter gives `Gpu` + fallback, and otherwise the result is `Auto`. `allowSoftware` is
  always false. This matches `cpuChosen` plus `cpuOnly`, and every branch is tested.
- **Factory.** It captures `std::optional<GpuAdapterInfo>` by value and resolves the adapter on the calling (worker)
  thread. The `gpu.select-device` span covers both paths, and `TimingSpan` keeps its parent in a thread-local, so it
  is safe on a worker. The default path's error texts equal `createHardwareContext`'s. Software refusal moved to
  `openRenderDevice` with the same `info.name` detail. `createAppGpuContext` is untouched, and its users
  (`ExportQueue.cpp:50`, `PreviewRenderer.cpp:228`) are unchanged until A6/A7, so the step changes no behaviour.
- **`GpuRenderDevice`.** The temporary checkpoint dies after `readBack()`. `progress` is forwarded. A null context is
  rejected. `gpuContextOf` is the single `dynamic_cast` (noexcept on the pointer form), and both outcomes are tested.
- **Wording.** `describeForApp` matches `GpuExport` for every kind the app sees. `Disabled`/`PlatformDefault` are
  documented as unreachable and are tested. The trailing `return problem.detail;` keeps `-Wreturn-type` quiet.
- **Style and build.** Include spelling and groups follow CLAUDE.md. The code is in `arraw`/`arraw::app`, and the
  brief forms are right. No GPU type reaches a public header (`AppSettings.h` is private). The sources are in the
  right targets, and nothing is over-engineered. The step is ready to commit once the nits are fixed, and it can be
  committed without them.

## A4 — CLI device options in one place (round 1)

Scope: `git diff HEAD` (`src/cli/DeviceChoice.{h,cpp}`, `src/cli/ExportCommand.cpp`,
`tests/test_Cli.cpp`); no untracked files. `just format-check` is clean.

Verdict: a faithful refactor. No behaviour change found, no blocker.

Equivalence checked:
- `cpuOnly` was `Cpu || (Auto && (disabled || !byDefault))`. Now it is
  `!triesDevice(policyOf(..), env)`, and for each kind that gives Cpu → true,
  Auto → `!(byDefault && !disabled)`, Gpu (`fallBack = false`) → false. Same result. Gpu
  combined with the switch is still refused earlier, in `parseDeviceOptions`.
- `applicationKindFor` matches the old branch in `runExportCommand` (Core / Gui for OpenGL /
  OffscreenDevice).
- The help texts and error messages are word for word the same. `commandUsageError(err,
  "export", ..)` is what the local `usageError` wrapped, and the existing `[cli][gpu]` tests
  pass unchanged.

Findings, most severe first:

1. **Low: weaker tests than the plan promised.** The plan asked for "--device maps to the
   policy" to cover auto, cpu, gpu, **gpu2**, with and without `--allow-software`, **and
   OpenGL**. The new case leaves out gpu2 and OpenGL. It also calls `policyOf` directly, so
   `parseDeviceOptions` gets no unit test. The OpenGL-implies-`gpu` rule and the
   switch usage error are covered only end to end, through `export` (test_Cli.cpp:1251–1280).
   - Fix (a): add `parseDeviceOptions` cases on a `QCommandLineParser` fed through
     `addDeviceOptions` (`--device gpu2` keeps adapter 2; `--gpu-backend OpenGL` under auto
     gives `Gpu`; an unknown backend or device gives `nullopt` and code 2).
   - Fix (b): add only the missing gpu2 and OpenGL rows to the policy test.
   - B8 (`tool run`) will reuse `parseDeviceOptions`, so (a) is worth doing now.
2. **Low: `applicationKindFor` and `policyOf` trust an invariant they do not enforce.**
   `DeviceOptions{Auto, OpenGL}` built by hand rather than by `parseDeviceOptions` gives
   `Core` on a CPU-default platform, or `OffscreenDevice` after a GPU fallback. Qt then
   aborts once it tries OpenGL without a display platform. The field brief documents the
   invariant, which is enough today. Options:
   - (a) leave it;
   - (b) apply the rule inside `policyOf` (treat `backend == OpenGL` as `Gpu`), so the
     invariant holds wherever the options come from;
   - (c) assert it in debug builds.
3. **Nit: leftover "request" naming after the rename.** `buildRequest`, its
   `@return The request`, and the locals named `request` now handle `ExportArguments`. A5
   rewrites most of these anyway. Renaming them to `buildArguments` / `arguments` now would
   keep the rename honest.
4. **Nit: the field name differs from the plan.** The plan says `DeviceOptions::choice`; the
   code uses `device`. That gives `request.devices.device.kind` (devices/device). `choice`,
   or naming the member `deviceOptions`, would read better.
5. **Nit: the header got heavier.** `DeviceChoice.h` now includes `GpuContext.h` (and through
   it `DeviceImage.h`), `RenderDevice.h` (Develop, DevelopState, LensCorrection, ...) and
   `Cli.h`. These reach `GpuTestCommand.cpp` and `test_Cli.cpp`. The header is private and
   `GpuBackend` is needed for the default member initialiser, so this is acceptable. Note
   it in case compile times matter.
6. **Info: `gpu-test` still declares its own `--device` / `--gpu-backend` /
   `--allow-software`.** The reason is its `--backend` alias, its different help text, and no
   OpenGL-implies-gpu rule. This is outside A4's scope, but "in one place" is true only for
   `export` (and later `tool run`). Optionally say so in the plan.

Style: the includes are correctly quoted and grouped. The Doxygen briefs use verb forms for
functions and noun forms for the struct and fields. The code is in the `arraw::cli`
namespace. Nothing is over-engineered.

## A4 — CLI device options in one place (round 2)

Scope: `git diff HEAD` (`src/cli/DeviceChoice.{h,cpp}`, `src/cli/ExportCommand.cpp`,
`tests/test_Cli.cpp`); no untracked files. `just format-check` is clean.

Verdict: still a faithful refactor, and ready to commit. Nothing blocks it. I checked the
equivalence again. `cpuOnly` is now `!triesDevice(policyOf(..), env)`, which gives the same
answer for Cpu, Auto and Gpu. `applicationKindFor` gives the same result as the old branch. The
help texts and the usage errors match word for word, because the local `usageError` is
`commandUsageError(err, "export", ..)`. The existing end-to-end OpenGL and switch cases
(test_Cli.cpp:1250–1295) still pass unchanged.

### Round 1 resolution

- #1 (weak tests): **mostly fixed.** There is a new `parseDeviceOptions` case (defaults,
  unknown device, unknown backend, the switch), OpenGL goes through the parser, and a gpu2 row
  was added. The remaining gaps are under finding 2.
- #2 (unenforced OpenGL invariant): left as is, option (a). This is acceptable.
- #3 (leftover "request" naming): **half fixed.** See finding 1.
- #4 (`devices.device`): not changed. See finding 4.
- #5 (heavier header) and #6 (`gpu-test` keeps its own options): unchanged, as accepted.

### Findings, most severe first

1. **Nit: the rename is still incomplete.** `buildRequest` is now `buildArguments`. The
   parameters and locals that hold an `ExportArguments` are still called `request`:
   `cpuOnly` (ExportCommand.cpp:1093), `createContext` (:1101), `exportAll` (:1131) and
   `runExportCommand` (:1493, `const auto request = buildArguments(..)`). So are the briefs
   "Whether the request develops…" (:1092) and "@param request What was asked for" (:1098).
   - (a) Rename them to `arguments` now.
   - (b) Leave them: A5 deletes `cpuOnly` and `createContext` and rewrites `exportAll`, so
     only :1131 and :1493 would survive A5.
2. **Low: a few test gaps remain in the new parser case** (test_Cli.cpp:1554).
   - Nothing checks that `--device gpu2` keeps adapter 2 through `parseDeviceOptions`. The
     gpu2 row in the policy test (:1535) adds nothing, because `DevicePolicy` has no adapter
     field. That row is the same as the plain `gpu` row. The adapter matters, because B8's
     `tool run` will pass `options.device.adapter` to the factory.
   - The "unknown backend" section does not check `code`. The "unknown device" section checks
     only `code != 0`. Both should check `code == cli::UsageError`.
   - Nothing unit-tests that the backend is matched in any case (`--gpu-backend OpenGL`).
   - The test name says "…the switch with the command's name". The switch section never
     checks that the name is in the message. Nothing unit-tests the OpenGL wording of the
     switch error ("--gpu-backend opengl, which is --device gpu,"). That wording is covered
     end to end at :1264.
   - Fix: add three or four assertions, all in this one test case.
3. **Nit: the policy test also tests the parser and the application kind.** "--device maps to
   the policy the library applies" (:1519) also runs `parseDeviceOptions` and asserts
   `applicationKindFor == Gui`. The application-kind test (:1592) repeats that assertion in its
   last row. Moving the OpenGL parser rows into the `parseDeviceOptions` case would keep each
   test about one thing. This is cosmetic.
4. **Nit: the `devices.device.kind` naming is unchanged** (from round 1, #4). The plan named the
   field `choice` (`DeviceOptions::choice`). Renaming it now is cheap. Once B8 uses the field,
   the rename touches more places.
5. **Nit: one detail of a comment was lost.** The old comment in `runExportCommand` said that
   every backend other than OpenGL goes through the headless platform "whatever
   QT_QPA_PLATFORM says". The brief of `applicationKindFor` keeps only "Only OpenGL needs a
   display server's platform". Optionally restore the clause there, because B8 will read that
   brief.

### Checked and fine

- No behaviour change: the help text, the messages, the exit codes and the application kind
  are as before. `parseDeviceOptions` takes the command name, so B8 can reuse it with `tool`.
- Includes: `.cpp` has its own header, then `"Command.h"`, then Qt, then std. `.h` has
  `"Cli.h"` and `"GpuContext.h"` (both private), then `<RenderDevice.h>` (public), then std.
  The quotes and the groups are right. `QCommandLineParser` is forward-declared in the header.
- Doxygen: the functions have verb briefs (Declares, Reads, Gives, Picks). The fields and the
  boolean have noun or "Whether" briefs. Everything is in `arraw::cli`.
- Lifetime and threads: the new code holds no state, and the functions are pure apart from
  reading the environment. Nothing is over-engineered: these are three free functions and one
  aggregate.

## A5 — The CLI exports through Renderer (round 1)

Scope: `git diff HEAD` (only `src/cli/ExportCommand.cpp`, +51/−97). `just format-check` is clean.
I compared it line by line with the removed `cpuOnly`/`createContext`/`developOnDevice`/fallback
block, `Renderer.cpp`, `openRenderDevice`, `triesDevice`, `policyOf` and `GpuRenderDevice.cpp`.
I found no blocking defect. Startup wording, the order of `GpuFallback`/`CpuUsed`/`GpuUsed`/`GpuFailed`,
the per-input fallback text (lost suffix included) and dropping a lost device all match the old code.

1. **Low/medium: the subject's path is now narrowed eagerly for every input (Windows).**
   `renderer.develop(..., input.string())` (`ExportCommand.cpp:1286`) converts the path to a narrow
   string for every input, even when nothing falls back. The old code converted it only when it
   logged. On Windows, `path::string()` goes through the ANSI code page: it mangles names it
   cannot map, or throws `std::system_error` for them. The observer then rebuilds the path with
   `std::filesystem::path(subject)`, so a name outside the code page does not survive the round
   trip. Review finding 9 asked for exactly this kind of Windows non-ASCII care. `StreamDiagnostics`
   already narrows with `subject->string()` when it prints, so this partly predates the change,
   but the throw inside the per-input `try` is new. Options:
   (a) the lambda ignores `subject` and reads a `const std::filesystem::path*` to the current input
   that the loop updates; (b) pass `input.generic_u8string()` reinterpreted as `char` and rebuild the
   path from `char8_t`; (c) a later core change makes the subject a `std::filesystem::path`.
   (a) is the smallest and keeps the CLI the same.
2. **Low: a small change in the `--device gpu` message after a device is lost.** Before, under
   `--device gpu` a failure was rethrown and the lost context was kept, so every later input failed
   with whatever `developOnGpu` threw on a lost context. Now `Renderer` drops the lost device and
   records `standing_ = Lost`, so later inputs fail with the first failure's text (`missing()`). The
   exit code and the failure of each input stay the same, but the per-input message changes. This
   is arguably better, but the step promised no behaviour change, so record it in the plan or ADR.
   Nothing tests it, since the lost path cannot be triggered (`test_GpuExport.cpp:338`).
3. **Low: wordProblem has no test.** The `LostDuringInput` suffix and the `PlatformDefault` →
   `GpuDisabled` mapping (the Windows quirk kept on purpose) are covered by no CLI test. The CLI
   factory is hard-wired, so a fake device cannot get in. Options: (a) accept it and note it next to
   `test_GpuExport.cpp:338`; (b) move `wordProblem` to `DeviceChoice` (`cli::describeProblem`) and
   unit-test each `DeviceProblemKind` there. B8 (`tool run`) will need the same wording anyway.
   (b) is cheap and removes later duplication.
4. **Nit: Doxygen.** `wordProblem` has a good verb brief but no `@param`/`@return`. The other
   helpers in the file have them.
5. **Nit: stale comment.** "One device for the batch, created here on the main thread": the
   device is now made by `renderer.prepare()` on the next line, and the comment is still true. The
   second half ("no device image outlives an iteration") now depends on `GpuRenderDevice::develop`
   reading back before it returns. It does (`readBack()` at `GpuRenderDevice.cpp:35`), so it is fine.
   Consider pointing to that guarantee rather than repeating it.

Checked and fine:
- Threads and lifetime: the `Renderer` is built, prepared, used and destroyed on the main thread.
  It is declared after `log`, so the observer's `&log` capture outlives no one. `--device cpu`
  and a disabled `Auto` never call the factory (`triesDevice` is false), so `applicationKindFor`'s
  Core application is still safe.
- Startup equivalence:
  - `Auto` with the switch on, or Windows → `GpuFallback(GpuDisabled)` + `CpuUsed`.
  - `Cpu` → `CpuUsed` only.
  - `Gpu` ignores the switch, as before (`fallBack=false`).
  - Factory throw → `Unavailable` with the exception text.
  - Software adapter → `describe(GpuSoftwareRefused, name)`.
  - `GpuUsed` values: `gpuBackendName` + `deviceName`.
- Host planning comes before the device (`planFor` in `Renderer::develop`), so `invalid_argument`
  still fails the input on either device. `--device gpu` rethrows the original exception.
- Includes: `"GpuRenderDevice.h"` (private, `src/gpu`) is in quotes, `<Renderer.h>` (public) is in
  angle brackets, and the groups are in the right order. No over-engineering: one switch function
  replaces three helpers.

## A5 — The CLI exports through Renderer (round 2)

Scope: `git diff HEAD` (`src/cli/ExportCommand.cpp`, `include/Renderer.h`, `src/core/Renderer.cpp`,
`tests/test_Renderer.cpp`, `tests/gpu/test_GpuRenderer.cpp`, one line in `export-batch-plan.md`).
No untracked files. `just format-check` is clean. Round 1 findings 1, 2 and 4 are addressed: the subject is
now a `std::filesystem::path` end to end (option c, matching the plan's own A2 signature at
`export-batch-plan.md:236`, which A2 had drifted from), the `--device gpu` lost-device message
change is written into the plan, and `wordProblem` has `@param`/`@return`. I found no blocking defect.

1. **Low: `wordProblem` is still untested (round 1 finding 3, open).** The `LostDuringInput` suffix,
   `PlatformDefault` → `GpuDisabled` (the Windows quirk kept on purpose) and `SoftwareRefused` →
   `GpuSoftwareRefused` are reached by no test. The CLI factory is hard-wired and the lost path cannot be
   triggered (`test_GpuExport.cpp:338`). Options: (a) move it to `DeviceChoice` as
   `cli::describeProblem` and add a table test over every `DeviceProblemKind`. B8 (`tool run`) needs
   the same wording, so the duplication would be removed early. (b) Accept it and leave a note next
   to `test_GpuExport.cpp:338`. I recommend (a).
2. **Low (scope): the public API changed in a step listed as touching only `ExportCommand.cpp`.**
   `Renderer::ProblemObserver` and `Renderer::develop` now take `const std::filesystem::path&` instead
   of `std::string_view`. The change is right: it matches the plan and fixes the Windows narrowing.
   There are no other callers yet (A6 has no observer), so nothing breaks. Still, note in the step or
   commit message that this is an A2 correction, so the history does not show A5 as CLI-only.
3. **Nit: an empty subject becomes a present-but-empty subject.** The observer always sets
   `.subject = subject` (`ExportCommand.cpp:1138`), and `Diagnostic::subject` is
   `std::optional<path>`. A `develop` call without a subject would log an empty subject rather than a
   batch-level line. The CLI always passes `input`, so nothing shows today. Either write
   `subject.empty() ? std::nullopt : std::optional(subject)`, or say in the `ProblemObserver` brief
   that the subject may be empty.
4. **Nit: the plan note's form.** The added line at `export-batch-plan.md:429` is one unwrapped
   ~200-character line, in a list whose other entries wrap at about 100 characters. It sits between
   "Tests" and "Size" without a bold label. Wrap it and label it (for example
   **Behaviour change:**) so a later reader does not miss the exception to "no behaviour change".
   Consider one sentence in ADR 062 as well, because the step's acceptance says "identical CLI output".
5. **Nit: the comment above `Renderer renderer(...)` is unchanged (round 1 finding 5).** It still
   holds, but "no device image outlives an iteration" now depends on `GpuRenderDevice::develop`
   reading back before it returns (`GpuRenderDevice.cpp:35`). Point to that rather than restating it.

Checked and fine:
- `Renderer.h` drops `<string_view>` and adds `<filesystem>`, and nothing else in the header used
  `string_view`. The include groups and quotes in `ExportCommand.cpp` are still correct.
- `test_Renderer.cpp` compares `subject.generic_string()` with `"a.dng"`, which is portable for an ASCII
  name. `test_GpuRenderer.cpp` only has its lambda signature updated.
- Under `--device gpu`, after a loss: `Renderer` rethrows the first failure (the input fails), drops the
  device, and later inputs throw `missing()` with the same detail. These are caught by the per-input
  `catch (const std::exception&)` → `InputFailed`, so exit codes and the set of failing inputs are
  unchanged, as the plan note says.
- Threads and lifetime are as in round 1: everything happens on the main thread, and `log` outlives
  the renderer and its observer.

## A6 — ExportQueue renders through Renderer (round 1)

Scope: `git diff HEAD` (`src/app/ExportQueue.{h,cpp}`, `src/app/ui/MainWindow.cpp`,
`tests/test_ExportQueue.cpp`, `tests/test_SpotsEndToEnd.cpp`). There are no untracked files.

Verdict: the step is correct and close to the plan. I found no correctness or threading bug. The
mapping from the old `Device` + `AppSettings` pair to `appDevicePolicy` matches what the app
rendered before: cpuOnly, the switch, the alias and the Windows default all give `Cpu`, with no
reason given. Every reason string matches the old one: creation failure, software refused,
per-input failure, `... (the device is lost, so the rest is exported on the CPU)` and
`GPU device lost`. `GpuRenderDevice::develop` still develops to `Stage::Effects` and reads back.
The `Renderer` is built, used and destroyed inside `run()` on the worker. All findings are minor.

### Findings (most severe first)

1. **Tests: the old queue-level GPU behaviours are now untested (medium).** `GpuExport` held
   three behaviours with app wording, and the new test covers only one of them (`InputFailed`):
   - Loss: the job that loses the device reads `"<what()> (the device is lost, ...)"`, the device
     is destroyed on the worker, and later jobs read `"GPU device lost"` without a retry. Use
     `control.throwOnDevelop = true; control.lost = true;`, enqueue two jobs, then check both
     reasons, `control.created == 1` and `control.destroyed == 1` while the queue is still alive.
   - Creation failure: every job carries the factory's reason (`failFactory`), not only the first.
   - Success: `onGpu == true` with an empty `fallbackReason`. Nothing in the queue tests checks
     that `outcome.onGpu` reaches the result. `tests/gpu/test_GpuExport.cpp` does not use the
     queue.
   After `collector.waitFor`, reading `control` from the test thread is safe: the collector's
   mutex orders it after the worker's writes.

2. **Tests: "Desktop CPU preference overrides automatic export rendering" no longer shows that no
   device is made (low).** The old `Device::Cpu` promised to work "without ever creating a GPU
   device". The test now passes the real `appDeviceFactory`, so it cannot check that. Two options:
   (a) keep `appDevicePolicy({.cpuOnly = true}, ...)` but pass `test::fakeDeviceFactory(control)`,
   then `REQUIRE(control.created == 0)`; (b) leave it as is, since the policy mapping is tested in
   `test_AppSettings`. Also, the test builds the policy with `DeviceEnvironment{}`, but the queue
   gets the default `currentDeviceEnvironment()`. That does no harm under `Cpu`, but it is
   inconsistent. Pass `DeviceEnvironment{}` to the queue too.

3. **Deviation: an extra `DeviceEnvironment` constructor parameter (low, justified).** The plan's
   signature is `(onResult, DevicePolicy, RenderDeviceFactory = {}, LensDatabaseSource = {})`.
   The new parameter makes the fake-device test independent of `ARRAW_DISABLE_GPU` in the test
   environment, so I would keep it. Two side effects:
   - `MainWindow.cpp:226-227` calls `currentDeviceEnvironment()` twice. Read it once into a local,
     or let the queue's default supply it.
   - Defaults: the old default was `Device::Auto`, which used the GPU. The new default,
     `DevicePolicy{}` with no factory, is the CPU alone. No caller relies on the default, but the
     `@param factory` text ("empty for the CPU alone") is the only hint. Either remove the
     defaults for `policy`/`factory`, or say in the brief that a default-built queue never uses
     the GPU.

4. **Behaviour change: a non-`std::exception` thrown by the device no longer falls back (low,
   inherited from A2).** `GpuExport` caught `...` and exported on the CPU with "Unknown error
   while developing on the GPU". `Renderer::develop` catches only `std::exception`, so such a
   throw now fails the job. Real `GpuContext` code throws `std::exception` types, so this is
   theoretical. Fix it in `Renderer` (add a `catch (...)` → `InputFailed`), or note the change.
   The plan says "no behaviour change".

5. **Behaviour change: planning errors no longer carry a GPU reason (negligible, arguably a fix).**
   Before, invalid settings failed on the GPU first (so `fallbackReason` was set) and then on the
   CPU (so `error` was set). Now `Renderer` plans on the host and throws, so only `error` is set.
   `MainWindow` shows `error` first, so users see no difference.

6. **`cpuChosen` stays (note, expected).** The plan says it goes in A6, but the preview still
   uses it (`MainWindow.cpp:200`) until A7. That is fine. Make sure A7 deletes it. For one step,
   the export and the preview choose a device by two code paths that give the same answer.

7. **Style nits.**
   - `ExportQueue.cpp`: `const ImageBuffer& developed = outcome.image;` is a needless alias. Pass
     `outcome.image` directly, and make `outcome` `const`.
   - `ExportQueue.h:100`: "for the app, appDevicePolicy" will not link in Doxygen. Write
     `::arraw::app::appDevicePolicy` (and `::arraw::app::appDeviceFactory` for `factory`).
   - The `environment_` member brief, "The switch and the platform default.", could say
     "applied by the worker's renderer" to match the briefs around it.
   - Includes follow CLAUDE.md: `"AppSettings.h"` in quotes, `<Renderer.h>`/`<RenderDevice.h>`
     in angle brackets, groups in order. `ExportQueue.h` no longer includes `AppSettings.h`, which
     is good because it shrinks the header's dependencies.

No over-engineering: the change is net −48 lines and removes a class.

## A7 — PreviewRenderer opens its device through the shared policy (round 1)

Scope: `git diff HEAD` (`src/app/PreviewRenderer.{h,cpp}`, `src/app/AppSettings.{h,cpp}`,
`src/app/ui/MainWindow.{h,cpp}`, `src/core/BrushCoverage.h`, `tests/test_PreviewRenderer.cpp`,
`tests/gpu/test_GpuPreviewRenderer.cpp`, `tests/test_AppSettings.cpp`,
`tests/test_SettingsDialog.cpp`). There are no untracked files.

Verdict: correct, and close to the plan. I found no correctness or threading bug. What I
checked:
- **Thread ownership.** The device is opened in `GpuPreview::create()`, on the worker, on the
  first `prepare()`. It lives in the `std::optional<GpuPreview>` local of `run()`, so it is
  destroyed on the worker before the thread ends. `factory_`, `policy_` and `environment_` are
  declared before `worker_`, so they are initialised before the worker copies them.
- **Destruction order.** `dropIfLost()` and `~GpuPreview()` clear the ladders and the uploaded
  levels, and only then reset the device. The member declaration order (`device_` first) gives
  the same order implicitly.
- **No cached context.** Every GPU call goes through `context()`, which calls
  `gpuContextOf(*device_)` at the call. Nothing keeps a context.
- **Policy mapping.** `appDevicePolicy` matches the old `cpuChosen` / `cpuOnly` logic: cpuOnly,
  the switch, the alias and the Windows default without an adapter all give `Cpu`, so no
  `GpuPreview` is built.
- **Reason strings.** All are unchanged: "Software rasteriser refused: <deviceName>" (via
  `info().name`, the same as the context's `deviceName`), "Selected GPU is unavailable: X", the
  exception text, "Unknown error while creating the GPU device" and "GPU device lost".
  "CPU selected in Settings" is gone, but the preview never showed it.

### Findings (most severe first)

1. **Tests: the drop order on a real device is still untested (medium).** In "A lost device is
   dropped after the ladders and previews continue on the CPU", `FakeRenderDevice` has no GPU
   context. So no ladder or uploaded level ever exists on it, and the "after the ladders" half
   of the name is not exercised. The test proves the drop, the CPU takeover, that the device is
   never reopened, and that it was opened on the worker. That is useful, but the risky part of
   the step (resources destroyed after their device) is covered only by reading the code. I
   confirm the order is right. Options:
   (a) Accept review as the check, and rename the test to what it proves, e.g. "A lost device is
       dropped on the worker and previews continue on the CPU".
   (b) Add a test-only way to mark a `GpuContext` lost (for example a `GpuTesting.h` hook), and
       add a GPU-suite case that renders on the GPU, marks the context lost, renders again, and
       checks `"GPU device lost"` with no validation error or crash.
   (c) Defer it to a later step and record that in the plan.

2. **Tests: the new shared-policy test is skipped on hardware GPUs (low-medium).** "The preview and
   an export share the policy: ..." calls `SKIP` unless the test backend is a software
   rasteriser. On a developer machine with a real GPU it never runs. The same claim can be
   tested everywhere in `test_PreviewRenderer.cpp`: use `FakeDeviceControl{.software = true}`
   with `appDevicePolicy({}, gpuEnvironment)`, then expect
   `fallbackReason == "Software rasteriser refused: Fake adapter"`, `created == 1` and
   `destroyed == 1` while the renderer is alive. Build a `Renderer` with the same policy and
   factory and compare the two reasons. Keep the GPU test as the end-to-end check.

3. **Dead code: `createHardwareContext` has no callers left (low).**
   `src/gpu/GpuContext.h:414` and `src/gpu/GpuContext.cpp:960`: its only user was
   `createAppGpuContext`. `appDeviceFactory` now goes through `gpuDeviceFactory`, and
   `openRenderDevice` does the software refusal. Delete it in this step, or list it for a later
   cleanup step.

4. **`MainWindow.cpp` reads the environment twice (low; repeats A6 finding 3).** It passes
   `appDevicePolicy(runningSettings_, currentDeviceEnvironment())` and then a second
   `currentDeviceEnvironment()` to the constructor. Read it once into a local and pass it to
   both (the export queue as well). That way the policy and the environment it is applied in
   cannot differ.

5. **The default constructor changed what it does (low).** `PreviewRenderer(onResult)` used to try
   the app's GPU (`Device::Auto` + `createAppGpuContext`). Now it means `DevicePolicy{}` with no
   factory: the CPU alone, with a `GpuPreview` built that never opens anything. No production
   caller relies on the default, and the CPU tests now pass `cpuPolicy` explicitly. Still,
   either remove the `policy`/`factory` defaults or say in the brief that a renderer built with
   the defaults never uses the GPU. As a minor follow-on, `run()` could skip building
   `GpuPreview` when there is no factory and the policy is not `Gpu`, though that is harmless
   as it stands.

6. **New reason text outside `describeForApp` (low, acceptable).** `noPreviewPath` ("The render
   device cannot render previews") is reported for a device without a GPU context. The plan
   says `reason()` is `describeForApp` of the standing problem or the per-source reason. The app
   cannot reach this case, because `appDeviceFactory` always makes a `GpuRenderDevice`. Such a
   device is also kept open for the renderer's lifetime without being used. Two options:
   (a) Keep it, as now; tests need it.
   (b) Drop the device as soon as `gpuContextOf` returns null, so nothing idle is held.
   Either is fine. I would note the deviation in the plan.

7. **Data race in the lost-device test, possible but not seen (low).** `control.lost` is a plain
   `bool`. The test thread writes it, and the worker reads it in `FakeRenderDevice::lost()` from
   `prepare()`. The test's comment is right only while the worker is idle between requests,
   which holds today: the histogram is not wanted, the view is whole-frame (so no fallback
   refresh), and the source has a single level. If a later change adds background work after a
   result, TSan will flag the race. Making `FakeDeviceControl::lost` a `std::atomic<bool>`
   would remove the dependency.

8. **Out of the file list: `BrushCoverage.h` renames `slots` to `slotCount` (info).** This is
   presumably needed because Qt's `slots` macro is now included before `BrushCoverage.h` in
   `test_GpuPreviewRenderer.cpp` (through `AppSettings.h`). The fix is right; mention it in the
   commit message.

9. **Style (info).** Include spelling and groups follow CLAUDE.md: `"GpuRenderDevice.h"`,
   `"AppSettings.h"` and `"support/..."` are quoted, and `<RenderDevice.h>` and `<Renderer.h>`
   use angle brackets. The Doxygen briefs read correctly (noun forms for fields, verb forms for
   functions). `MainWindow.h` now includes `"AppSettings.h"` itself, because
   `PreviewRenderer.h` no longer pulls it in. That is correct.

## A8 — Naming in core, Unicode-safe (round 1)

Scope: `include/ExportNaming.h`, `src/core/ExportNaming.cpp`, `tests/test_ExportNaming.cpp`, the
call sites in `MainWindow.{h,cpp}` and `ExportCommand.cpp`, and the CMake lists. The move matches
the step: the functions are in `arraw`, the code calls no `.string()`, names are built from path
parts, keys are lower-cased `generic_u8string()`, and the CLI's `extensionFor` is gone. On Linux
behaviour does not change. The existing test cases moved unchanged; only their tags changed, to
`[export][naming]`. `ExportDialog.cpp` is on the step's file list but never used `ExportPaths`,
so leaving it alone is correct.

1. **Bug (medium; latent, since nothing calls it yet): `uniquePath` can loop forever.**
   `src/core/ExportNaming.cpp` `uniquePath`: if `exists(candidate, error)` reports an error (for
   example `EACCES` on a parent folder the process cannot search, or `ENOTDIR` because a parent is
   a file), every candidate fails the same way. `n` then counts up until `int` overflows, which is
   undefined behaviour, and the call never returns. The hook (B-steps) will call this on generated
   results, so a permission problem would hang the batch thread. Options:
   (a) return the candidate on error and let the write report the real failure;
   (b) throw `std::filesystem::filesystem_error` on the first error;
   (c) cap the attempts (for example 10000) and throw. (a) or (b) is simplest. Add a test that
   uses a path under a regular file (`file.txt/shot.jpg`), which gives `ENOTDIR` on every platform.
2. **Correctness (low): `uniquePath` treats a dangling symlink as free.** `exists` follows links,
   so a broken link at `shot.jpg` is returned and the writer then writes through it. Use
   `symlink_status(candidate, error)` and check for `file_type::not_found`. The brief should also
   say the answer holds only at the moment of the call. A10/A11's write step must not assume it
   still holds (TOCTOU).
3. **Style (low): wrong include spelling in the test.** `tests/test_ExportNaming.cpp` includes
   `"ExportNaming.h"`, but the header is now public in `include/`, so CLAUDE.md asks for
   `<ExportNaming.h>`. Other tests do the same for public headers, e.g. `<ExportSettings.h>`. It
   should also go in its own group after the (empty) repo-private group, ahead of Catch2. In
   `src/core/ExportNaming.cpp` the file's own header is written `<ExportNaming.h>`. CLAUDE.md asks
   for `"..."` on the own header, as `Renderer.cpp` does. Some core files, such as
   `ExportSettings.cpp`, already use angle brackets, so this one is a nit.
4. **Test weakness (low): the non-ASCII test proves nothing on Linux.** "Names and numbering keep
   non-ASCII stems intact" would also pass against the old `.string()` code on Linux, where narrow
   strings are UTF-8. It only guards Windows, which is acceptable, but a comment should say so,
   so no one mistakes a green Linux run for coverage. `std::filesystem::u8path` is deprecated in
   C++20 and may warn. `path(u8"Fotó_日本_Ünï")` is the idiomatic form.
5. **Test hygiene (low): `uniquePath` test.** It uses a fixed `temp_directory_path() /
   "arraw-unique-path-test"`. If a check throws, the folder is left behind, and two concurrent
   suite runs (two build trees) would clash. `tests/support/TempDir.h` exists for exactly this.
   Use `arraw::test::TempDir`.
6. **Doc (low): `numberedPath` brief says "the next numbered name".** It gives the *n*-th, not the
   next. Also, for a path with no extension the result is `<stem>_<n>` with no dot. Suggested
   wording: "Gives a path numbered `n`: `<stem>_<n><ext>` beside it."
7. **Over-engineering (nit): `lowered` is a template.** Both remaining callers pass
   `std::u8string`, so a plain `std::u8string lowered(std::u8string)` is simpler. CLAUDE.md allows
   templates only when they significantly simplify things.
8. **Known limitation, unchanged (info).** Case-folding is ASCII-only, so `É`/`é` are not seen as
   a collision on case-insensitive Windows or macOS volumes. macOS NFD versus NFC normalisation is
   also ignored. Keys compare full paths textually, so a source in `/out/./` or given by a relative
   path is not recognised as being in `/out`. All of this predates the step. It should be written
   down in the `targetPaths` brief, or picked up in A9 (preflight), where `weakly_canonical` on
   the folder would close the path-spelling hole.
9. **CLI call site (info).** `outputDirectory / suggestedPath(input.filename(), format)` is the
   same as before, but reads round-about, since it strips a parent that is not there.
   `outputDirectory / suggestedPath(input, format).filename()` or a one-line `stem() += "." +
   suffixOf` both read more directly. The old comment about the narrow code page now refers to
   code that has moved into `suggestedPath`, so trim or move it.

Verdict: acceptable once item 1 is fixed (before any B-step calls `uniquePath`), and items 3 and 5
are worth doing now. The rest are nits.

## A8 — Naming in core, Unicode-safe (round 2)

Scope: the same files as round 1, re-read after the fixes. Round 1 items 1–8 are addressed:
- `uniquePath` uses `symlink_status` and throws on an error it cannot read past.
- The includes are fixed: own header `"ExportNaming.h"`, test `<ExportNaming.h>` after
  `"support/TempDir.h"`.
- The tests use `TempDir`.
- `lowered` is a plain function.
- The `numberedPath` brief is corrected.
- The limits are written down in the `targetPaths` brief.
- The non-ASCII test is commented as Windows-only protection.

I traced `targetPaths` (now `numberedPath(folder / (stem + ".ext"), n)`), `withSuffix` (`+=` instead of
`string() + "."`) and the CLI destination (`outputDirectory / suggestedPath(input.filename(), …)`)
against the old code. All three give the same names for every ordinary input, so the promise of no
behaviour change on Linux holds. No threading or lifetime concerns: all functions are pure, except
`uniquePath`, which only queries the filesystem. Nothing references `ExportPaths` or `extensionFor`
any more outside docs.

1. **Doc/behaviour mismatch (low): `uniquePath` does not throw for `ENOTDIR`.** libstdc++ (and
   MSVC) report a missing parent *and* a parent that is a file as `file_type::not_found`, with
   `error` also set. The `not_found` test runs before the `error` test, so
   `uniquePath("file.txt/shot.jpg")` returns the path, and the later write reports the failure.
   That is a reasonable outcome (option (a) from round 1), but the brief says "@throws … if a path
   cannot be checked". Either say "a path whose folder is missing or is a file is returned as is;
   the write reports it", or test `error` first except for `ENOENT`. Pin whichever is chosen with
   the `file.txt/shot.jpg` test suggested in round 1. Only `EACCES` is covered now, and that test
   is skipped as root and on Windows, so in the container and on CI the throwing branch may never
   run.
2. **Test robustness (low): the `EACCES` test can leave a locked folder behind.** If anything
   between `permissions(sub, none)` and the final `permissions(sub, owner_all)` throws, for example
   an unexpected exception from `exists`, the folder stays mode 000. `QTemporaryDir`'s recursive
   removal then fails silently and leaves a directory in `/tmp`. A small scope guard that restores
   the permissions would fix this. Nit.
3. **Edge-case change (nit, pathological).** For a source with an empty stem (e.g. a path ending in
   a separator), the old code numbered `"" + "_2" + ".jpg"` = `_2.jpg`. The new code numbers the
   plain name `.jpg`, which `std::filesystem` treats as a dot-file stem with no extension, so it
   gives `.jpg_2`. No real input reaches this (the inputs are files), so this is information only.
4. **Theoretical UB (nit).** `uniquePath`'s `int n` loop overflows only after 2^31 taken names. No
   action is needed, but a cap with a throw would make the loop provably finite, if wanted.
5. **CLI comment (nit).** `// The name comes from the shared naming code.` adds nothing.
   `suggestedPath(input.filename(), …)` still strips a parent that is not there. Round 1 item 9
   (use `suggestedPath(input, format).filename()`, or drop the comment) is still open. It is
   harmless.
6. **Test nit.** `const path stem = std::filesystem::path(u8"…")` repeats the type. Write
   `const path stem{u8"…"}`. There is no test of `numberedPath` on a path with no extension, which
   the brief documents. A one-line check would pin it.

Style: Doxygen briefs are in the right forms. The public functions are in `arraw`. The include
groups follow CLAUDE.md. I could not run `clang-format` in this environment (not installed), so run
`just format-check` before committing. There is no over-engineering.

Verdict: ready to commit. Item 1 (choose and document the `ENOTDIR` behaviour, plus a test) should
be done before a B-step calls `uniquePath`. The rest are nits.

## A9 — Collisions and preflight in core (round 1)

Scope: `git diff HEAD` plus untracked `include/ExportBatch.h`. I checked it against plan step A9,
ADR 062 (Naming, CollisionPolicy, Preflight) and the answered open question 1 (companions
protected). The app change does what was promised: a RAW+JPEG shot exported as JPEG into its own
folder now skips the camera JPEG instead of overwriting it. The new app test covers this.

Findings, most severe first:

1. **The Duplicate check compares lower-cased path strings, not files (medium, latent).**
   `preflightExports` uses `nameKey(destination)` (lower-cased `generic_u8string`, not normalised)
   for "an earlier item has the same destination". This causes three problems:
   - On a case-sensitive file system, `/out/X.png` and `/out/x.png` count as a Duplicate even
     though they are different files.
   - `/out/./x.png` or `/out/sub/../x.png` against `/out/x.png` is **not** caught, and neither is a
     relative path against an absolute one, or two paths through a symlinked folder.
   - The CLI's current rule uses `sameFileIn(destination, written)` keyed by `pathKey`
     (weakly_canonical). It catches the second case and does not have the first.

   No app caller hits this today: under `Number`, `targetPaths` already folds case, and the app
   never sets its own destinations. A12 will move the CLI onto this function, and the CLI then
   changes behaviour. Fix: key `written` by `pathKey` and use `sameFileIn` (as for the reads). If
   case-folding duplicates on every OS is wanted for portability, document that in the
   `PreflightState::Duplicate` brief and add a test.

2. **Under `Number`, an item's own destination is not part of the numbering (low-medium,
   latent).** `targetPaths` gets only the unnamed inputs. An item with `destination =
   /out/x.png` next to an unnamed `x.nef` gives the second item `/out/x.png` as well, and it is
   reported `Duplicate`. The function brief says repeats are "numbered under
   DuplicateNames::Number". For the same reason, `targetPaths` does not avoid the inputs of
   items that have their own destinations. Either seed the numbering with the explicit
   destinations and all inputs, or document that `Number` applies only among the unnamed items.
   Add a test for the mixed case. No caller mixes the two yet, but A10/A11 (hook, single-photo
   batch-of-one) will.

3. **`pathKey`/`sameFileIn` are now duplicated (low, plan deviation).** The plan says to make
   "the CLI's `pathKey`/`sameFileIn` a private helper of `ExportNaming.cpp`", and the A9 file list
   includes `src/cli/ExportCommand.cpp`. The core copy was added, but
   `src/cli/ExportCommand.cpp:90-120` still has its own. That is understandable while the CLI does
   not call preflight yet. Either remove the CLI copy in A12 (note it in the step) or say now why
   it stays.

4. **The app folds `Duplicate` into "would overwrite a photograph" (low).** In
   `MainWindow::exportShotsImpl`, `Duplicate` is counted under the "overwrite a photograph"
   message. Under `DuplicateNames::Number` it cannot happen, so the branch is dead and its wording
   would be wrong if it ever ran. Drop `Duplicate` from that condition (or assert it cannot
   happen), or give it its own message.

5. **Tests are weak in places (low).**
   - No test for the state precedence (IsInput before Duplicate before Exists), which the
     `PreflightEntry::state` brief promises. For example, two items whose shared name is also a
     companion should both be `IsInput`.
   - No test where the destination is a hard link or symlink to an input. This is the reason for
     the `isSameFile` fallback, and it can run on Linux CI.
   - No test where an item's own destination is an input.
   - No test for `Exists` on a numbered name (`x_2.png` already on disk).
   - "Preflight writes nothing" uses inputs that do not exist, so the IsInput/Exists code paths
     barely run in it. Use real files in a temp dir so the test exercises the stat paths.

6. **`preflightExports` is declared in `ExportBatch.h` but defined in `ExportNaming.cpp`
   (nit).** This is acceptable for now because the helpers live there, but move the definition
   to `src/core/ExportBatch.cpp` when A10 creates it, so the .h/.cpp pairs stay semantic.

7. **The Refuse naming takes a detour (nit).** `naming.folder / suggestedPath(inputs[k].filename(),
   format)` reads oddly. `folder / numberedPath(...)` or building `stem() += "." + suffix` directly,
   as `targetPaths` does, would be clearer.

8. **There is now a name shadow (nit).** `MainWindow` has a nested `struct ExportBatch`, and the
   file now also includes the public `<ExportBatch.h>`. They do not clash today (there is no
   `arraw::ExportBatch` type, and the nested name wins inside members). Renaming the nested
   struct (e.g. `BatchReport`) before A10/A11 add more `ExportBatch*` names would avoid confusion.

9. **Preflight runs on the GUI thread (nit, not a regression).** The cost is weakly_canonical per
   input and companion, a stat per destination, and an O(reads) `isSameFile` scan for each
   destination that exists. The old code always did an O(N²) `isSameFile` scan, so this is no
   worse. The comment "A batch is small" is not true for a whole-folder app export, so either
   reword it or key the fallback by file identity later.

Style:
- Includes: quoting and grouping follow CLAUDE.md (own header `"ExportNaming.h"`, public
  `<ExportBatch.h>`, std last). The test uses `<fstream>`, which is included.
- Doxygen briefs are noun forms for types and fields and verb forms for functions
  (`companionsOf` "Lists…", `pathKey` "Gives…").
- Everything is in namespace `arraw`.
- `CollisionPolicy`, `SharedPixels` and `ExportItem::document`/`pixels` are unused, but the plan
  asks for them in this step, so they are not over-engineering.

Verdict: ready to commit for the app. Fix items 1 and 2, or at least document them and add
tests, before A10–A12 put the CLI and the hook on `preflightExports`. Items 3–5 are cheap and
worth doing now.

## A9 — Collisions and preflight in core (round 2)

Scope: `git diff HEAD` plus untracked `include/ExportBatch.h`. Checked against plan step A9,
ADR 062 (Naming, CollisionPolicy, Preflight, Rejected alternatives) and the answered open
questions (companions protected).

Status of round 1:
- Fixed: 2 (numbering now avoids every input and every explicit destination, with tests), 4
  (Duplicate has its own message and the comment says it cannot happen), 5 (precedence, symlink,
  own destination that is an input, numbered `Exists`, and "writes nothing" on real files), and 7
  (`plainTarget`).
- Documented rather than changed: 1. Earlier destinations are now keyed by
  `lowered(weakly_canonical)`, which fixes `.`/`..`/relative/symlinked-folder paths, and the
  brief states that letter case is folded on every OS. See finding 1.
- Still open: 3, 6, 8, 9 (see findings 4 and 7).

The app behaviour is as promised: a companion is skipped as "would overwrite a photograph"
instead of prompting Replace/Skip, and nothing else in `exportShotsImpl` changed (`skipExisting`
still re-stats at enqueue time). I found no threading or lifetime issues:
`FilmStrip::companionsOf` returns a copy, and everything runs on the GUI thread as before.

Findings, most severe first:

1. **Duplicate folds letter case on every OS, which differs from the CLI rule the ADR names
   (medium, latent until A12).** `ExportNaming.cpp:231` keys `written` by `pathNameKey`
   (ASCII-lower-cased canonical path). ADR 062 says "`Refuse` is the CLI's rule". The CLI's rule
   (`ExportCommand.cpp:1198`) uses `sameFileIn` against files already written, so on Linux it
   writes both `out/IMG.jpg` and `out/img.jpg`. Once A12 moves the CLI onto preflight, the second
   file is refused on Linux. ADR 062 explicitly rejects "Unifying the naming rules … silently";
   this change is documented in the header brief but is not recorded as a behaviour change in the
   plan (A12) or asked about. There is a second, smaller difference: the CLI refuses a repeat only
   "once the first was written", so if the first file fails, the second is still allowed. A pure
   preflight cannot know that, so A11's per-item recheck has to keep the CLI semantics. Options:
   (a) accept the change, add it to A12's "Behaviour change" line, and add a test pinning
   `X.png`/`x.png` → `Duplicate`; (b) fold case only when the destination folder is
   case-insensitive (probe it once, as the case-insensitive test does); (c) keep the CLI's
   check-after-write in A11 and treat the preflight `Duplicate` as advisory. I lean (a) because it
   is portable and simple, but it is the user's decision.

2. **File-system errors and dangling symlinks read as `Ready` (low).** `std::filesystem::exists(…,
   error)` at `ExportNaming.cpp:240` (and in `sameFileIn`) returns false both on error (e.g.
   EACCES/ENOTDIR on the folder) and for a dangling symlink at the destination. Writing through
   the dangling symlink later creates its target somewhere else. The app had the same behaviour
   before, so this is not a regression. It is inconsistent with `uniquePath`, which throws on the
   same condition (round 1 of A8). Options: use `symlink_status` so a link of any kind counts as
   `Exists`, and/or report an error as `Exists` (conservative) or as a new state. At minimum,
   say in the brief that errors read as "not there".

3. **The hard-link fallback is still untested, and a few cases are unpinned (low).** The new
   symlink test is caught by `pathKey` (`weakly_canonical` resolves the link). It never reaches
   the `isSameFile` loop in `sameFileIn`, which is the only code that sees hard links (and case
   on a case-insensitive file system). Add a `create_hard_link` case; it runs on Linux CI. Also
   missing:
   - a test pinning the documented case-folded `Duplicate` on a case-sensitive file system;
   - an app-test check that the skip detail is the "would overwrite a photograph" text, since the
     new test only counts "1 file(s) skipped".

4. **Plan deviation: the CLI still has its own `pathKey`/`sameFileIn` (low, round 1 item 3).**
   The A9 file list includes `src/cli/ExportCommand.cpp` and says to make these "a private helper
   of `ExportNaming.cpp`". `ExportCommand.cpp:90-120` is unchanged, so the two copies are now
   identical code. Either note in A12 that it removes the CLI copy, or remove it now. The CLI
   cannot reach an anonymous-namespace helper, so removing it now would mean declaring the helper
   in a private `src/core` header.

5. **`targetPaths` is now dead in production and no longer what `Number` does (nit).** The app
   no longer calls it. Its numbering keys by raw `nameKey`, while preflight keys by canonical
   `pathNameKey` and also avoids explicit destinations. Yet `ExportNaming.h:15` ("see
   ::arraw::targetPaths") and `MainWindow.h:294` ("names the files with ::arraw::targetPaths")
   still point at it. The function-pointer `key` parameter of `numberedTargets` exists only to
   keep `targetPaths`' old keying, which is mild over-engineering. Options:
   - drop `targetPaths` and move its tests onto `preflightExports`;
   - make it use `pathNameKey` and drop the parameter;
   - at least fix the two stale doc references.

6. **"In any letter case" is ASCII-only (nit, pre-existing).** `lowered` folds only `A`–`Z`, so
   the claim at `ExportBatch.h:74-76` and `ExportNaming.h:61` is too strong. `Été`/`été` are not
   treated as one name, while macOS and Windows file systems treat them as one. Narrow the wording
   ("in any ASCII letter case") or leave a note. Proper Unicode folding is not worth doing here.

7. **Still open from round 1, fine to defer to A10 (nit).**
   - `preflightExports` is defined in `ExportNaming.cpp` rather than `ExportBatch.cpp`.
   - `MainWindow`'s nested `struct ExportBatch` shadows the new header's name.
   - The comment "A batch is small" at `sameFileIn` is untrue for whole-folder exports. When
     many destinations exist, the fallback is O(destinations × (inputs + companions)) stats on the
     GUI thread. That is the same order as before, but companions roughly double it.

8. **Style (nit).**
   - `pathNameKey` (`ExportNaming.cpp:158`) has no `///` brief.
   - `numberedTargets` documents only two of its five parameters.
   - `test_ExportNaming.cpp` uses `std::string` and `std::uintmax_t` without `<string>` and
     `<cstdint>`.
   - Includes are otherwise quoted and grouped per CLAUDE.md, briefs use the right noun/verb
     forms, and everything is in `arraw`.
   - `CollisionPolicy`, `SharedPixels` and `ExportItem::document`/`pixels` are unused but
     required by the plan for this step.

Verdict: ready to commit. Before A11/A12 put the CLI on preflight, decide finding 1 and record
the decision in the plan. Findings 2–3 are cheap and worth doing now. The rest can ride along
with A10.

## A9 — Collisions and preflight in core (round 3)

Scope: `git diff HEAD` plus untracked `include/ExportBatch.h`. Checked against plan step A9, ADR
062 and the answered open questions (companions protected).

Status of round 2:
- Fixed: 2 (`symlink_status`, so a dangling link or an unstattable path is `Exists`, with a
  test), 3 partly (hard-link test added; it reaches the `isSameFile` fallback), 5 partly (the
  stale `MainWindow.h` reference now names `preflightExports`), 6 (wording now "ASCII"), and 8
  (`pathNameKey` brief, all `numberedTargets` parameters, `<string>`/`<cstdint>`).
- Still open: 1, 4, 7, the rest of 3 and 5 (see below).

No threading or lifetime issues: everything still runs on the GUI thread, and
`FilmStrip::companionsOf` returns a copy.

Findings, most severe first:

1. **"Skip existing" no longer skips everything it counted (medium, app regression from the round
   2 fix).** Preflight now counts a dangling symlink, or a path whose stat fails (e.g. EACCES), as
   `Exists`, so the user is asked "N file(s) already exist". But the enqueue loop
   (`MainWindow.cpp:3698`) still re-checks with `std::filesystem::exists(targets[i], ignored)`,
   which follows links and returns false on error. With "Skip existing", the dangling link is
   therefore exported anyway, and the write goes through the link to its target, which can be
   outside the chosen folder. The skipped count is also lower than the count in the prompt. Before
   A9, both checks used `exists()`, so they agreed: a dangling link was never counted and always
   written. Options:
   - (a) re-check with `symlink_status(...).type() != not_found`, the same test preflight uses
     (keeps the late re-stat);
   - (b) skip on `entries[i].state == PreflightState::Exists` (one source of truth, but no late
     re-stat);
   - (c) factor a small `destinationOccupied(path)` helper and use it in both places.

   I lean (a) or (c). Add an app test: a dangling `a.jpg` link plus `SkipExisting` leaves the
   link dangling and reports one file skipped. Also note that the app now prompts for a dangling
   link, a small behaviour change the step does not list.

2. **Case-folded `Duplicate` on every OS is still unrecorded (medium, latent until A12; round 2
   item 1).** The header documents it, but plan A12 is still titled "no behaviour change", and no
   test pins `X.png`/`x.png` → `Duplicate` on a case-sensitive file system. Today the CLI writes
   both on Linux. There is also a related edge case. An entry that is `IsInput` (never written)
   still occupies `written`. On Linux, item 0 with destination `/d/A.png`, which is its own input,
   followed by an item named `/d/a.png` under Refuse gives `Duplicate` for the second, conflicting
   with a file that will not be written. Decide (a/b/c from round 2), record the decision in A12,
   and add the pinning test. Inserting into `written` only for entries that are not `IsInput`
   would fix the edge case.

3. **The `ExportBatch.h` briefs claim more than the code does (low).**
   - `preflightExports`: "checked against every input and companion of the batch, by ASCII letter
     case on a case-insensitive file system" is garbled. No ASCII folding is applied to reads. The
     key is the canonical path, and the file system (`isSameFile`) decides case and hard links.
     Suggest: "by path, then by asking the file system (which sees links and, where it ignores
     case, letter case)".
   - `PreflightState::Exists`: "a path that cannot be checked counts as existing" is not true for
     ENOTDIR. libstdc++ maps ENOENT and ENOTDIR to `not_found` without an error, so a destination
     under a "folder" that is a regular file reads `Ready`. The write fails later, which is
     harmless, but narrow the wording ("a path whose check fails other than by not being there").

4. **Tests still missing (low).**
   - The app test "…skips the camera JPEG" checks only "1 file(s) skipped". It does not check that
     the detail is the "would overwrite a photograph" text (round 2 item 3).
   - There is no test pinning case-folded `Duplicate` (finding 2).
   - There is no app test for the dangling-link prompt and skip (finding 1).

5. **The CLI keeps its own `pathKey`/`sameFileIn` (low, plan deviation; round 2 item 4).**
   `ExportCommand.cpp:90-120` duplicates the new private helpers, although the A9 file list names
   `src/cli/ExportCommand.cpp`. Record in A12 that it removes the copy.

6. **`targetPaths` lives on only for its tests (nit; round 2 item 5).** Production no longer calls
   it. Its keying (raw `nameKey`) differs from preflight's (`pathNameKey` plus explicit
   destinations), and the `key` function-pointer parameter of `numberedTargets` exists only to
   preserve that difference. Options: drop it and move its tests onto `preflightExports`, or switch
   it to `pathNameKey` and drop the parameter. Also, its brief now reads "a stem met again, in
   ASCII letter case": say "in any ASCII letter case".

7. **Deferred to A10, still fine (nit).**
   - `preflightExports` is defined in `ExportNaming.cpp`, not `ExportBatch.cpp`.
   - `MainWindow`'s nested `struct ExportBatch` shadows the header's name.
   - The comment "A batch is small" in `sameFileIn` is untrue for whole-folder exports.

Style: includes are quoted and grouped per CLAUDE.md (`<ExportBatch.h>` public, std last).
Doxygen briefs use noun forms for types and fields and verb forms for functions. Everything is
in `arraw`. `CollisionPolicy`, `SharedPixels` and `ExportItem::document`/`pixels` are unused, but
the plan requires them in this step.

Verdict: fix finding 1 before committing; it is small. Finding 2 needs a user decision before
A11/A12. The rest are cheap or can wait for A10.

## A10 — One photograph's export in core (exportPhoto) (round 1)

Scope: `git diff HEAD` plus the untracked `src/core/ExportBatch.cpp` and
`tests/test_ExportBatch.cpp`. I checked them against plan step A10, the diagnostics routing
table ("Where an export's diagnostics go"), ADR 062 and the answered open questions (an
unreadable sidecar fails the file everywhere). The order (open, snapshot, sidecar check, edit,
lens, decode, develop, write) matches the CLI loop at `src/cli/ExportCommand.cpp:1219-1285`.
Device problems never reach `warnings`, and nothing in the front ends changes.

Findings, most severe first:

1. **A RAW with no recorded white balance gets the same warning twice in `warnings` (medium,
   shows up in A13).** When core opens the photograph itself (the sidecar path, which is the
   default and what the app's batch will use), `openDocument` → `readImageMetadata` →
   `rawimport::readMetadata` reports `SubstitutedWhiteBalance` (`RawImport.cpp:431`). Then
   `loadImage` reports it again (`RawImport.cpp:470`). Both go into `result.warnings`, so the
   app's toast will repeat the sentence. The CLI comment at `ExportCommand.cpp:1214` ("The
   decode is then not asked to repeat the warning") is why the CLI discards the decode log. The
   decode test gets around this by handing over a document, so it never sees the problem.
   Options: (a) add a decode entry only when no entry with the same notice and subject is already
   in `general.kept`; (b) collect the decode log only when the document was given (the core
   opened nothing); (c) amend the table in the plan/ADR. Add a test with
   `linear-32x24-nowb.dng` and no document, expecting exactly one warning.

2. **The plan's test "metadata that cannot be written is MetadataUnwritable" is missing (medium,
   test gap).** Only the read half ("Metadata that cannot be read is a warning") exists. The
   `MetadataUnwritable` branch depends on matching the text "Cannot write the metadata" in
   `exportImage`'s message (`isMetadataFailure`). If that wording changes, the branch silently
   becomes `Other`, and A12 will word the CLI hint ("pass --metadata none") from this problem.
   This is the one place a test is really needed. Ways to trigger the failure: a TIFF/JPEG
   destination plus a selection whose write fails (for example a read-only or invalid XMP
   packet), or a seam in `exportImage`. Better still, have `exportImage` throw a typed exception
   so there is no string to match. Either way, add the test.

3. **With no destination and an empty `naming.folder`, the file is written into the process's
   working directory (low-medium, latent).** The code is
   `spec.naming.folder / suggestedPath(item.input.filename(), …)`, and `filename()` strips the
   source folder. With `folder` empty, the result is a bare relative `frame.jpg`.
   `exportSpecOf` and a default `ExportSpec` both leave `folder` empty. A future caller (A13 or
   the hook) that relies on "named by spec.naming" without setting a folder writes next to the
   cwd, not the photograph. Either fall back to `suggestedPath(item.input, format)` (beside the
   source, which is what that function's brief promises), or fail the file with `Other` and a
   clear message. Document the choice in the `ExportSpec::naming` brief.

4. **`spec.snapshot` is silently ignored when `useSidecars` is off and no document is given
   (low).** The photograph then exports bare with no snapshot applied and a `Written` status. The
   CLI forbids this combination at parse time (`ExportCommand.cpp:1049`). In core the field brief
   says only "needs the sidecar". Fail it as `SnapshotMissing` (or `Other`, "snapshots live in
   the sidecar") so a library caller can't get the wrong look without being told. Add a test.

5. **The "cancelled" test does not reach the post-develop check (low, weak test).** The channel
   is cancelled before the call, so `loadImage` throws `Cancelled` straight away. The explicit
   `progress->cancelled()` check between develop and write, which is what guarantees "no file"
   when the renderer returns normally after a late cancel, is never run. Add a case that cancels
   from inside `spec.edit` or in a fake device's develop, with pixels shared so that decode does
   not throw first.

6. **The order of `warnings` is not the order things happened (low).** `collect()` adds all of
   `general.kept` (open, edit, *metadata write*), then the decode entries, so a decode warning
   comes after a metadata-write warning. If (1) is fixed by deduplicating, it is simplest to
   record decode entries into `general.kept` without forwarding (a second tee mode) or to
   insert them at their position. Otherwise, document the order in the `warnings` brief.

7. **The edit's diagnostics are not tested (low, test gap).** The table says `spec.edit` entries
   go live and into `warnings`, and A12's CLI flags depend on that. No test records from the
   edit lambda and checks both. One extra assertion in the existing edit-order test would cover
   it.

8. **Small simplifications and style (low).**
   - `describeInto` is a template only to take two always-true lambdas and one
     severity filter. A plain loop in `collect()` plus the one filtered loop for lens notices is
     shorter. Its Doxygen is also missing `@param out`.
   - `TeeLog` has two jobs, teeing and watching for the sidecar. `lensLog` carries an unused
     `sidecarUnreadable`. That is acceptable, but the brief could say the flag only applies to
     the open.
   - `#include <Sidecar.h>` in `ExportBatch.cpp` appears unused (`openDocument`/`withSnapshot`
     come from `Snapshots.h` via the header).
   - The `ExportFileResult::warnings` brief says "of a written file", but it is also filled for
     failed files (the unreadable-sidecar test relies on that). Reword it.
   - Test helpers `exposed` and `bytesOf`, and the `Rig` members, have no briefs. That is minor
     and consistent with other test files.

No threading or lifetime problems found. `TeeLog` holds a reference to `log` only for the
call. `lensDatabase` is called on the calling thread, which the provider's brief allows. The
shared pixels are held by `shared_ptr` for the whole develop. "Never throws" holds except for
allocation failure in `collect()`/the result's setup outside the `try`, which is acceptable.

## A10 — One photograph's export in core (exportPhoto) (round 2)

Scope: `git diff HEAD` plus the untracked `src/core/ExportBatch.cpp` and
`tests/test_ExportBatch.cpp`, checked against plan step A10, the diagnostics table, ADR 062, the
answered open questions and round 1.

Round 1 status: 1 (white-balance warning twice) is fixed by `holdsSame` and has a test. 3 (cwd)
is fixed in `exportPhoto`, but see new finding 1. 4 (snapshot without sidecar), 5 (late cancel),
6 (order), 7 (edit diagnostics) are fixed and tested. From 8, `describeInto` is now a plain
`describeAll`, the `Sidecar.h` include is gone, and the `warnings` brief is reworded. **2 (no
`MetadataUnwritable` test) is still open.**

Findings, most severe first:

1. **`exportPhoto` and `preflightExports` now name an unnamed item differently when
   `naming.folder` is empty (medium, latent until A11).** `exportPhoto` falls back to
   `suggestedPath(item.input, …)`, which is beside the photograph. `preflightExports` uses
   `plainTarget(input, naming.folder, …)`, which with an empty folder gives a bare relative
   `frame.jpg` (the cwd). So preflight checks one path and the export writes another. A11 also
   "names the destination (explicit, or by `spec.naming`)", which would make a third copy of the
   rule. Options: (a) one private helper (for example `plainDestination(item, naming)`) used by
   `plainTarget`/preflight, A11 and `exportPhoto`, with "empty folder = beside the source"
   written into the `ExportNaming::folder` brief; (b) make an empty folder an error in both;
   (c) have `exportPhoto` require a destination or a folder. In every case, add a preflight test
   with an empty folder.

2. **The plan's test "metadata that cannot be written is MetadataUnwritable" is still missing
   (medium, test gap, carried from round 1).** The branch depends on the substring "Cannot write
   the metadata" (`MetadataEmbedding.cpp:327`) and is never run. A12 will word the CLI's
   `--metadata none` hint from this problem. Either add a test that makes `embedMetadata` fail,
   or swap the string match for a typed exception (`MetadataWriteError : std::runtime_error`)
   thrown at that line and caught by type. The typed exception removes the fragility, so it is
   preferred. (No partial file is left when this fails, because the metadata is embedded in
   memory before the write.)

3. **A given `item.document` whose sidecar was unreadable exports as written (low, needs a
   decision before A13).** `general.sidecarUnreadable` is only set when core opens the file, and
   `OpenDocument` has no flag for it. If the app hands over the open document of a photograph
   whose sidecar could not be read, the file is written with the bare look, and the only sign is
   a `MetadataNotCarried` warning when metadata is on. The user's answer was "fails the file
   everywhere". Options: (a) say in the `ExportItem::document` brief that the caller vouches for
   the document, so A13 must not pass one from an unreadable sidecar; (b) add
   `bool sidecarUnreadable` to `OpenDocument` and check it here as well.

4. **Dead code and stale briefs (low).**
   - `CollectedDiagnostics lensNotices;` in `exportPhoto` is declared and never used.
   - `collect` is a lambda used exactly once. Inline it.
   - The `ExportFileResult::destination` brief says "empty when not named", but `exportPhoto`
     always names it now. It can be empty only for batch-level outcomes (A11). Say that instead.
   - The `exportPhoto` brief should say that `spec.naming.duplicates` is not applied (only the
     batch numbers names), so that a single call never writes `frame_2.jpg`.

5. **Small test weaknesses (low).**
   - "Warnings keep the order things happened in" checks only `warnings[0]`. Also check that
     `warnings[1]` is the `MetadataNotCarried` sentence, or the test passes when the order is
     reversed and the second entry is something unexpected.
   - "Decode warnings are collected but not logged live" checks the count but not that the one
     warning is the white-balance sentence.
   - "An unreadable sidecar fails the file unless sidecars are off" does not check that the
     snapshot path gives `SidecarUnreadable` rather than `SnapshotMissing` when both
     `spec.snapshot` is set and the sidecar is unreadable. The code handles this
     (`!general.sidecarUnreadable`), but no test pins it.

No new threading or lifetime problems: `TeeLog` lives only for the call, the provider runs on
the calling thread, and shared pixels are held by `shared_ptr` across develop. Includes, the
`arraw` namespace and the Doxygen noun/verb briefs follow CLAUDE.md. `LensDatabaseProvider` in
`LensResolution.h`, with the app alias pointing to it, matches the plan. No behaviour change in
the front ends.

## A10 — One photograph's export in core (exportPhoto) (round 3)

Scope: `git diff HEAD` plus the untracked `src/core/ExportBatch.cpp` and
`tests/test_ExportBatch.cpp`, checked against plan step A10, the diagnostics table, ADR 062, the
answered open questions and rounds 1–2.

Round 2 status: 1 (preflight and `exportPhoto` named an unnamed item differently) is fixed.
`plainTarget` now treats an empty folder as "beside the source", the `ExportNaming::folder` brief
says so, and a preflight test covers it. 3 (a given document from an unreadable sidecar) is
handled with option (a): the `ExportItem::document` brief says the caller vouches for it. 4
(dead `lensNotices`, the one-use `collect` lambda, the `destination`/`duplicates` briefs) is
fixed. From 5, the snapshot-plus-unreadable-sidecar case now has a test. **2 (no
`MetadataUnwritable` test) is still open, now for the third round.**

Findings, most severe first:

1. **There is still no test that a metadata write failure gives `MetadataUnwritable` (medium,
   test gap, open since round 1).** The plan's test name is "Metadata that cannot be read is a
   warning; metadata that cannot be written is MetadataUnwritable". Only the first half exists.
   `isMetadataFailure` matches the text `"Cannot write the metadata"`
   (`MetadataEmbedding.cpp:327`). The CLI matches the same text (`ExportCommand.cpp:1281`), so
   one rewording breaks both, and nothing would catch it. Options: (a) a typed
   `MetadataWriteError : std::runtime_error` thrown at `MetadataEmbedding.cpp:327` and caught by
   type in both places (preferred: no string, and A12 then drops the CLI's copy); (b) a test that
   makes `embedMetadata` fail, for example a TIFF destination with a selection whose Exiv2 write
   throws; (c) if neither is done now, write the test into A11/A12 explicitly so it is not
   dropped a fourth time.

2. **`exportPhoto` can write over its own input (low-medium, latent).** JPEG, PNG and TIFF inputs
   are supported (`ImageImport.cpp` uses QImageReader). With no destination and no folder, a
   `frame.jpg` exported as JPEG is named `suggestedPath(frame.jpg, Jpeg)` = `frame.jpg`, the
   input itself. An explicit `destination == input` does the same. The pixels are decoded first,
   so the write succeeds and the photographer's original is replaced. The brief does say
   "checks no collision: that is the batch's job". But `exportPhoto` is public, and B-step
   callers or scripts may call it directly. Overwriting the source is the one collision that
   cannot be undone. Options: (a) a cheap same-file check (the `sameFileIn` / `pathKey` logic
   from `ExportNaming.cpp`) that fails with `DestinationIsInput` before decoding; (b) state in
   the `exportPhoto` brief that the caller must never pass a destination equal to the input;
   (c) leave it to A11 and add a batch test for it there.

3. **The file's format and its suffix come from two different fields (low-medium).** The name
   uses `spec.naming.format`, and the encoder uses `spec.options.format`. A library caller who
   sets `options.format = Png` and leaves `naming` at its default gets `frame.jpg` holding PNG
   bytes. The test "A default spec writes beside the photograph…" has to set
   `spec.naming.format` by hand, which shows how easy this is to get wrong. `exportSpecOf` keeps
   the two in step, but a hand-built spec does not. Options: (a) name unnamed items by
   `spec.options.format.value_or(spec.naming.format)`; (b) fail with `Other` when both are set
   and differ; (c) say in the `ExportSpec::options`/`naming` briefs that the two must agree.

4. **The rule for naming a file is still written in two places (low).** `exportPhoto`'s
   three-way branch (destination / `folder / suggestedPath(filename)` / `suggestedPath(input)`)
   repeats `plainTarget`. A11 "names the destination (explicit, or by `spec.naming`)" will add a
   third copy. Round 2 option (a) was one helper. A small public function, for example
   `plainDestination(const ExportItem&, const ExportNaming&)` in `ExportNaming.h`, used by
   `plainTarget`, preflight, A11 and `exportPhoto`, keeps them in step. Related details:
   - `plainTarget`'s body is `suggestedPath`'s body with a different parent. It could be
     `folder.empty() ? suggestedPath(source, format) : folder / suggestedPath(source.filename(),
     format)`.
   - The behaviour change also reaches `targetPaths`, which passes its folder to `plainTarget`.
     Its `@param folder` brief ("Folder to write to") does not mention that an empty folder now
     means beside each source. No production caller passes an empty folder (`MainWindow.cpp:3640`
     passes the dialog's folder; the CLI does not call it), so this is about the brief only.

5. **Two test weaknesses from round 2 remain (low).**
   - "Warnings keep the order things happened in" still checks only `warnings[0]`. Add
     `CHECK(result.warnings[1] == describe(<the MetadataNotCarried entry>))`, or at least check
     that it contains the metadata sentence.
   - "Decode warnings are collected but not logged live" and "A decode warning is said once…"
     check only `warnings.size() == 1`, not that the one entry is the white-balance sentence. An
     unrelated warning taking its place would pass.

No threading or lifetime problems: `TeeLog` lives only for the call, the lens provider runs on
the calling thread, and shared pixels are held by `shared_ptr` across develop. `Cancelled`
derives from `std::runtime_error`, so the inner `catch` around `exportImage` sees it, but it
rethrows it, so routing is correct. Includes, the `arraw` namespace and the Doxygen noun/verb
briefs follow CLAUDE.md. The front ends do not change: `LensDatabaseSource` is now an alias of
`LensDatabaseProvider`, and the only front-end use of `preflightExports` passes a folder.

## A11 — runExportBatch in core (unused) (round 1)

Scope: `git diff HEAD` (`include/ExportBatch.h`, `include/MarksFilter.h`,
`src/core/ExportBatch.cpp`, `src/core/MarksFilter.cpp`, `src/cli/ShotInputs.{h,cpp}`,
`tests/test_ExportBatch.cpp`), checked against plan step A11, the A12/A13 steps that will
consume it, ADR 062 §5–6, the answered open questions and the A10 rounds.

Findings, most severe first:

1. **Under `DuplicateNames::Number` (the default) the batch checks one name and writes another,
   so it can overwrite an earlier export or an input (high, data loss).** `runExportBatch`
   checks `named[i].destination` from `preflightExports`, which numbers names (`IMG_2.png`) and
   keeps clear of every input. It then calls `exportPhoto(item, ...)` with the original item. When
   `item.destination` is empty, `exportPhoto` names the file again, without numbering
   (`folder / suggestedPath(filename)`). Concrete cases, under every `CollisionPolicy`:
   - `a/IMG.dng`, `b/IMG.dng` → folder `out`: preflight gives `out/IMG.png` and
     `out/IMG_2.png`. The second item passes the checks against `IMG_2.png`, then writes
     `out/IMG.png` over the first file's export.
   - Input `shoot/IMG.png` exported to PNG beside itself: preflight numbers the name to
     `shoot/IMG_2.png` because it avoids inputs, so `IsInput` is never raised. `exportPhoto`
     then writes `shoot/IMG.png`, **the input itself**. This is the case left open in A10 round
     3, finding 2.
   `ExportNaming::duplicates` defaults to `Number`, and every test uses unique stems with `.dng`
   inputs, so nothing catches this. Fix: copy the item and set
   `destination = named[i].destination` before calling `exportPhoto`. Better still, have
   `exportPhoto` take the resolved destination. That also removes the second copy of the naming
   rule (A10 round 3, finding 4). Add tests for both cases.

2. **`Overwrite` replaces a file this batch wrote earlier, which the CLI refuses today (high for
   A12, behaviour change).** `blocked && spec.collisions != Overwrite` lets
   `DestinationWrittenEarlier` through under `Overwrite`. In `ExportCommand.cpp:1198` the CLI
   refuses "would overwrite the export of …" **even with `--overwrite`**, and A12 maps
   `--overwrite` to `Overwrite`. The plan's own comment calls this case silent loss: "the later
   would silently replace the earlier one's export". Options: (a) refuse `WrittenEarlier` under
   every policy, as is done for inputs (preferred: the batch must not destroy its own output, and
   the app's numbered names never hit it); (b) refuse it under Refuse and Overwrite but skip it
   under Skip; (c) add a separate flag to the spec. There is no test of `WrittenEarlier` under
   Overwrite or Skip.

3. **"Written so far" is compared differently from the CLI and from preflight (medium, A12
   behaviour change).** `writtenKey` is `lexically_normal` with ASCII case folded on every OS.
   - On Linux, `a/IMG.dng` and `b/img.dng` exported to `-o out` name `out/IMG.png` and
     `out/img.png`, which are two different files. The CLI writes both today, because
     `sameFileIn` matches by exact `pathKey` or `isSameFile`. The batch refuses the second.
   - The other way round, no links are resolved (preflight's `pathNameKey` uses
     `weakly_canonical`). Two explicit destinations that reach one file through a symlinked
     folder, or as a relative and an absolute path, are not caught.
   Options: (a) keep the written map keyed by `pathKey` and use `sameFileIn` against the real
   files once they exist, as the CLI does (they do exist once written); (b) fold case only when
   the file system is case-insensitive. Either way, `writtenKey` and `inputKey` copy
   `ExportNaming.cpp`'s private `lowered`/`nameKey`/`pathKey`. Move those into a private
   `src/core` header and use them from both files.

4. **Cancelling during a file contradicts A13 and is leaky (medium, design).** A11 says
   "checks cancellation between files". A13 says a cancelled queue job lets "the file in progress
   finish, as today". The implementation also cancels mid-file, by throwing from the per-file
   callback, so A13 cannot keep its promise without bypassing `progress`. The mid-file path is
   also only best-effort:
   - the inner channel's flag is never set, so LibRaw's and the CPU rows' cancellation checks do
     not see it, and a stop happens only at the next thinned report;
   - `exportPhoto`'s post-develop `progress->cancelled()` reads the inner channel, which is
     always false. A cancel after develop's final report still writes the file.
   The header's "nothing more is written" therefore does not hold in that window. Options:
   (a) cancel only between files, as the plan says (simplest, and it matches A13); (b) keep
   mid-file cancel but document it as best-effort and give A13 a way to opt out; (c) give
   `ProgressChannel` a parent link so `cancelled()` forwards (larger change, needs its own ADR
   note).

5. **Per-file progress is not monotonic, and the test does not notice (medium-low).** For a RAW
   that is decoded, `exportPhoto` passes the channel to `loadImage` (which reports start to end,
   up to 1.0) and then to `renderer.develop` (which reports again from its own start). As a
   result `onProgress` for one index runs 0→1 and then 0→1 again. "Progress covers every file in
   order, and the last report is the end" only checks that `index` is sorted and that the very
   last report is 1.0. Options: (a) map decode to `[0, d]` and develop to `[d, 1]` in the
   per-file callback, keyed on `ProgressStep::Decode`; (b) document that a file's fraction
   restarts per phase. Add a test that the fraction within an index never decreases, and that
   every file's last report is 1.0.

6. **`ExportFileResult::index` does not map back to the caller's items once one is dropped
   (medium-low, A12/A13).** After the dedupe, `index` is a position in `distinct`. A13 keys
   `exportNames_` "by job and file". A caller that built names or rows per item can then only
   match by `input` path, which the batch itself compares by `weakly_canonical`. Options:
   (a) carry the original item position as well (`itemIndex`), or report the dropped repeats;
   (b) leave the dedupe to the front ends (the CLI already does it). The `files` brief mentions
   the problem but offers no remedy.

7. **Test gaps (medium-low).** Not covered:
   - `DuplicateNames::Number` with clashing stems (finding 1);
   - an input/output stem clash under Number (finding 1);
   - `WrittenEarlier` under Overwrite and Skip (finding 2);
   - a filter whose sidecar cannot be read giving `Failed`/`SidecarUnreadable`. This is the
     answered open question 2 and a new code path in `wanted`;
   - a filter applied to a given `document`, which reads its marks and not the sidecar's;
   - preflight throwing (every file `Failed`/`Other`);
   - `onProgress` not being called for skipped, refused or filtered files.
   "A repeated input is exported once" does not check that the result reports index 0 and the
   first item's input. A10 round 3, finding 1 (`MetadataUnwritable` test) is still open; the
   plan's fallback (c) was to carry it into A11, and it was not.

8. **Companions are `Failed`; the answered open question 1 says the app skips them (low,
   A13).** "A destination that is a companion of an input is skipped as 'would overwrite a
   photograph'". The batch gives `Failed` + `DestinationIsInput`, so A13 must recount it as a
   skip, or the app's tally and exit summary say "failed". Options: (a) leave it and note in A13
   that the app words `DestinationIsInput` as a skip (fine for the CLI, which fails it today);
   (b) a spec field that chooses Failed or Skipped for protected files. Decide before A13.

9. **"Never throws" is not quite true (low).** An exception from `callbacks.onFile` escapes
   `runExportBatch`. One from `onProgress` turns into a `Failed`/`Other` result for that file,
   with no hint that the caller's own callback caused it. Options: (a) document both in the
   briefs; (b) wrap `onFile` in try/catch.

10. **Style and small points (low).**
    - `#include <cctype>` in `ExportBatch.cpp` is unused (the case folding is hand-written).
    - `ExportCallbacks` fields have verb briefs ("Called with …"). CLAUDE.md asks for noun
      forms on fields, e.g. "Receiver of each file's progress …".
    - The plan and ADR design list name the type `ExportBatchCallbacks`; the code calls it
      `ExportCallbacks`. Either rename it, or record the change in ADR 062 (A14 amendments) now
      so it is not lost.
    - `wanted` reports through an out-parameter and also returns a bool. Returning
      `std::optional<ExportFileResult>` (or the status), or inlining the filter into the loop,
      reads more simply.
    - `ShotInputs.cpp`: the CLI error text is byte-identical to before (core adds "; its marks
      are unknown…", and the CLI adds "; fix the sidecar, or pass --no-sidecar"), so the CLI
      filter tests stay unchanged, as the step promised. `passesMarksFilter` still catches only
      `std::runtime_error`. That is as before, but `wanted` catches `std::exception`, so the CLI
      and the batch treat a non-runtime error from `readSidecar` differently.

No threading or lifetime problems: everything runs on the caller's thread, and the per-file
`ProgressChannel` and its by-reference lambda live only for the `exportPhoto` call. `Renderer&`
is used synchronously. Includes and the `arraw` namespace follow CLAUDE.md. No front end calls
`runExportBatch` yet.

## A11 — runExportBatch in core (unused) (round 2)

Scope: `git diff HEAD` plus the untracked `src/core/PathKeys.{h,cpp}`, checked against plan step
A11, the answered open questions, ADR 062 and round 1. Round 1 findings 1–7, 9 and most of 10 are
resolved:
- the item now carries the name that was checked;
- `WrittenEarlier` is never replaced, under any policy;
- written files are compared through the shared `pathKey`/`sameFileIn`, now in `PathKeys.h`;
- the batch cancels only between files;
- the non-monotonic progress is documented;
- `index` is the caller's position;
- the new tests cover all of the above.
The behaviour is now in line with today's CLI loop (`ExportCommand.cpp:1150–1205`): the dedupe,
the order of the checks, and the protection of inputs and companions.

Findings, most severe first:

1. **Names are reserved for files that are later filtered out or fail (medium, app-visible under
   `Number`).** `preflightExports` runs over every distinct item before the filter. With
   `a/IMG.dng` (filtered out) and `b/IMG.dng` (wanted) going to one folder, the only file
   written is `IMG_2.png`, and no `IMG.png` exists. The CLI is not affected: A12 will use
   `Refuse` naming, which gives plain names. The app's queue (A13, `Number`) will show it.
   Options:
   - (a) apply the filter in a first pass, before naming. The read is sidecar-only and cheap,
     but the marks are then read before the item's turn, which differs from the plan's wording;
   - (b) accept it and say so in the `runExportBatch` brief;
   - (c) name lazily per item, which means numbering against what was actually written (more
     code).

2. **A dangling symlink at the destination is now refused where the CLI writes through it (low,
   A12 behaviour change).** `occupied()` uses `symlink_status`, but the CLI uses `exists()`,
   which follows the link. Under Refuse, a dangling link at `out/a.png` makes the CLI write the
   link's target, while the batch fails the file with `DestinationExists`. This is arguably
   safer, and it matches preflight's convention (A9). Record it in A12's behaviour notes, or
   accept it explicitly. `occupied()` is also the third copy of this `symlink_status` test, after
   `uniquePath` and `preflightExports`. It could go into `PathKeys.h`.

3. **The companion TODO is still open (low, carried from round 1 finding 8).** A companion
   destination is `Failed`/`DestinationIsInput`, but the answered open question 1 says the app
   *skips* it. The `TODO(A13)` marks it, so it will not be lost. Note that under `Number` the
   batch numbers names clear of inputs but not of companions: a PNG input gets `pic_2.png`, while
   a camera `a.png` beside `a.dng` fails the file. This asymmetry may be deliberate (the CLI fails
   it today), but A13 should decide it together with the Skipped/Failed question.

4. **The sidecar error loses the CLI hint (low, A12 note).** When the filter's sidecar cannot be
   read, `result.error` holds the core text. `cli::passesFilter` adds "; fix the sidecar, or pass
   --no-sidecar", which A12 has to re-add when it words a `SidecarUnreadable` result, or the CLI
   message changes. `unwanted()` catches `std::exception`, but `passesMarksFilter` converts only
   `std::runtime_error`. This is harmless but inconsistent (round 1, 10, last bullet, still
   open).

5. **Test gaps (low).**
   - The A10 round 3 `MetadataUnwritable` test is still missing. There is no test in
     `tests/*.cpp`, so it carries over again. Assign it to A12 or later explicitly.
   - Not covered: preflight throwing (every file `Failed`/`Other`, with `onFile` per file);
     `onFile` throwing propagates; `onProgress` throwing fails only that file.
   - "A PNG exported to its own folder never replaces the input" loops three policies in one
     folder, but checks neither the status nor the count of written files per iteration. The
     second iteration is a Skip of `pic_2.png`, and the third overwrites it. It proves the input
     is safe, but would not notice a regression to `Failed`.
   - "Progress covers every file in order…" checks only the last report. Now that the
     non-monotonic progress is documented, add a check that each rendered file's last report is
     1.0, so A13's per-row bar can rely on it.
   - Two `-o`-style folder exports whose names map to one file on a case-insensitive file system
     are tested only through the SKIP probe (Linux path). That is acceptable for CI, but the
     Windows/macOS branch (`isSameFile`) is untested.

6. **`onProgress` index and `onFile` index mean different things (low, API wart).** Progress
   gives the position among *distinct* items, and the result gives the position among the
   *caller's* items. Both are documented, but a caller that keys rows by one cannot match the
   other without its own dedupe. Options:
   - (a) pass `positions[i]` to `onProgress` too, keeping `count` as the distinct total for
     "n of m";
   - (b) leave it as it is (A13 dedupes up front anyway).

7. **Style (low).**
   - `src/cli/ShotInputs.cpp` still includes `<Sidecar.h>` and `<PhotoMarks.h>`, which
     `passesFilter` no longer uses (check the rest of the file before removing them).
   - `src/core/ExportNaming.cpp` still includes `<optional>` (and possibly `<map>` only for
     `written`). Since the move to `PathKeys`, nothing in the file uses `std::optional`.
   - `src/cli/ExportCommand.cpp:90/105` keeps its own `pathKey`/`sameFileIn`, now duplicated in
     core. This is expected until A12 deletes the loop, but A12 should remove them rather than
     keep two copies.
   - `PathKeys.h`/`.cpp` follow CLAUDE.md: quoted private header, `arraw` namespace, noun brief
     for the alias, verb briefs for functions. `PathKeys.cpp` includes the public
     `<ImageExport.h>` for `isSameFile`, which is correct.

No threading or lifetime problems. Everything runs on the caller's thread. The per-file
`ProgressChannel` and its by-reference lambda (capturing `i`, `distinct` and `callbacks`) live
only for the `exportPhoto` call. `Renderer&` is used synchronously. The outer `progress` is only
polled, never reported to, as documented. Nothing was over-engineered: `ExportBatchCallbacks` is
two `std::function`s, and `ExportBatchResult` is a list plus counters. The type name now matches
the plan and the ADR. No front end calls `runExportBatch` yet, so the step makes no user-visible
change.

## A12 — The CLI exports through the batch (round 1)

Scope: `git diff HEAD` (only `src/cli/ExportCommand.cpp`, +119/−187, net negative as promised).
Checked against plan A12, ADR 062, the step entry and the answered open questions. Every
sentence of the old loop was traced through `runExportBatch`/`exportPhoto` and `wordFailure`.

**What I verified is identical:** check order (filter → is-input/companion → written earlier →
exists → export); the is-input check (`preflightExports` uses the same `pathKey` + `sameFileIn`
over inputs and companions, so hard links and case still count); dedupe by `pathKey`, first
occurrence wins; each failure sentence (input itself / "is X, which this export reads" /
"would overwrite the export of" / "already exists; pass --overwrite" / unreadable sidecar both at
the filter and at open / missing snapshot with its unreadable-entries count / "; pass --metadata
none"); diagnostics live to the log in the same order (open → edits → lens → render → write →
`Exported`/`InputFailed`), with the decode collected but not logged; the `applyEdits` subject
(`photo.path()` is the input path unchanged, see `openDocument`); the lens database loaded only on
demand; and the `BatchFinished` totals (`batch.files.size()` is the distinct count, as
`expanded.photographs.size()` was after its dedupe). `--snapshot` with `--no-sidecar` is a usage
error, so core's new "snapshots live in the sidecar" failure cannot be reached from the CLI. No
lifetime problems: `spec.edit`, `spec.lensDatabase` and `callbacks` capture locals of
`exportAll` that outlive the synchronous `runExportBatch`. Everything runs on the main thread.

1. **Timing spans no longer match the files (low).** `ExportCommand.cpp:1206–1231` opens a span
   before the batch and reopens one in `onFile` while `++ended < items.size()`. `items` is
   counted *before* the batch's dedupe, so:
   - with a repeated input there are fewer `onFile` calls than items, and one extra, empty
     `cli.export` span (with a fresh request id) is opened after the last file and closed after
     the batch;
   - with no inputs (only unreadable folders) an empty span is still emitted, where the old loop
     emitted none;
   - the first span now also covers the dedupe and `preflightExports`.
   Tests do not pin trace output, and it affects only `arraw.timing` users. Options:
   - (a) accept and note it in the comment;
   - (b) dedupe by `pathKey` in the CLI as before, so `items.size()` is the distinct count (this
     duplicates core);
   - (c) open the span lazily from `onProgress` (index change) and close it in `onFile`. Filtered
     or refused files then get no span, which is a different trace.
   I'd take (a), or (b) if the trace is meant to stay exactly the same.

2. **A dangling-link or unstattable destination is now refused (low, CLI-visible change).** The
   old code used `std::filesystem::exists(destination)`. That follows links, so a dangling link
   was written *through*, and a stat error threw a `filesystem_error` whose message became the
   failure. The batch's `occupied()` (A9/A11) treats both as existing, so without `--overwrite`
   the CLI now prints "… already exists; pass --overwrite to replace it". This is safer, but the
   step promised identical output, and the change is not recorded anywhere. Options:
   - (a) accept it and record it in ADR 062 / A14 as a deliberate hardening (recommended);
   - (b) restore follow-link semantics under `Refuse` in the batch.
   Related and unreachable in practice: if `preflightExports` throws, every file now fails with
   `Other`, where the old loop had no such path.

3. **`wordFailure` tells the two unreadable-sidecar failures apart by `warnings.empty()`
   (low, fragile).** The filter's failure (`unwanted`) collects no warnings, and `exportPhoto`'s
   always holds the `SidecarUnreadable` diagnostic. The two sentences therefore depend on an
   implementation detail of core. If the batch ever logs or collects anything on the filter path,
   the wording flips silently, and no test pins either full sentence. Options:
   - (a) a distinct `ExportProblem::MarksUnreadable` for the filter path (A13's app wording may
     want it too);
   - (b) keep it, and add a comment in core on `unwanted` saying the CLI relies on the warnings
     being empty.

4. **The "identical output" acceptance rests on loose pins (low, tests).** `test_Cli.cpp` and
   `test_CliSnapshots.cpp` match substrings such as "--overwrite", "--no-sidecar",
   "is the input itself", "which this export reads" and "no snapshot 1". The full sentences are
   not pinned: "; fix the sidecar, or pass --no-sidecar" (filter path), "; pass --no-sidecar to
   export without it", "; `info` lists the snapshots it has (it also holds N entries …)",
   "; pass --metadata none to export without it", and "already exists; pass --overwrite to
   replace it". I traced each one by hand, and they match. The step says no new tests. Consider
   exact-string pins in a later step (A13/A14), since the wording now lives in a switch that is
   easy to drift.

5. **Style (nit).**
   - `#include <exception>` in `ExportCommand.cpp` is now unused: its only user was the removed
     `catch (const std::exception&)`. `<ExportNaming.h>` (for `DuplicateNames`/`CollisionPolicy`)
     and `<ImageExport.h>` (for `isSameFile`) are still needed.
   - `onFile` silently ignores `Skipped` and `Cancelled`. Both are unreachable today: the policy
     is `Refuse`/`Overwrite`, and no cancel channel is passed. A one-line comment would stop a
     future `Skip` policy from dropping files without a word.
   - `wordFailure`'s brief is a verb form, as CLAUDE.md asks; the includes are grouped correctly;
     there is no new public API.

Nothing is over-engineered. The old `pathKey`/`sameFileIn` copies were removed, as the A11 review
asked. `SidecarWatch.h` stays, because `InfoCommand` still uses it. No blocking issues: A12 can be
committed once 1–3 are either accepted or fixed.

## A13 — ExportQueue runs batches; MainWindow builds them (round 1)

Scope: `git diff HEAD` (no untracked files): `src/app/ExportQueue.{h,cpp}`,
`src/app/ui/MainWindow.{h,cpp}`, `tests/test_ExportQueue.cpp`, plus `tests/test_SpotsEndToEnd.cpp`
(a mechanical port, needed because it builds `ExportJob`s) and a comment-only change in
`src/core/ExportBatch.cpp`. I checked the work against plan step A13, the review resolution (#8,
#17, #18) and the answered open questions 1 and 2.

What holds up:
- Worker lifetime and cancel. `running_` is set and cleared under `mutex_`. `cancel` outlives the
  `stop_callback`, which is declared after it, so the callback is destroyed first. A stop that
  comes before the callback is registered fires immediately. Core cancels only between files (the
  file's own channel only reports), so the file in progress finishes, as promised.
- The single export. It still checks `isSameFile` (#18), uses `Overwrite`, and shares the
  window's pixels with their options, which core compares against `decodeOptionsFor(photo)` as
  before. Its metadata (source, in-memory marks, selection) matches the old job's. The queue's
  lens database goes into its own copy of the spec, and the test pins that the shared spec is not
  mutated.
- The batch export. It is one job with `Overwrite`/`Skip` from the prompt and the destinations
  from the preflight. Items keep their companions, so the batch protects them as well (OQ1).
  Items have no document, so an unreadable sidecar fails the file in core (OQ2).

Findings, most severe first:

1. **The tally completes only when every item reports. A deduplicated input never reports, so
   the summary never shows and "wait, then close" never closes (medium, correctness).**
   `runExportBatch` exports an input once, keyed by `pathKey` with links resolved, and reports
   `index` = first occurrence. `exportShotsImpl` sets `tally.total = job.items.size()` and keys
   `exportNames_` by every item index. Two primaries that resolve to the same file (a link and its
   target, or the same path listed twice) pass the app's preflight: `DuplicateNames::Number`
   gives the second item `_1`, so it is `Ready`, not `Duplicate`. Only one result comes back, so
   `reported < total` forever. The status line stays on "Exporting…", the job's `ExportTally`
   leaks, and with `closeWhenIdle_` the window never closes. The same hang follows any exception
   that escapes `runExportBatch` mid-job. It is caught silently in `ExportQueue::run`, and the
   comment "report throws nothing" covers `report` but not `bad_alloc` from the item copies. The
   old one-job-per-file design always produced exactly one result per name. Options:
   - (a) add a per-job "done" signal to the queue: an `onJobEnd(id)` callback, or a final
     `ExportResult` flag. `MainWindow` then finishes the tally and erases the job's leftover names
     on it. This is the most robust option and also covers the throw path;
   - (b) deduplicate in `exportShotsImpl` with the same key core uses, and report the repeat as
     skipped ("listed twice"), so that `total` equals the number of distinct inputs;
   - (c) in `ExportQueue::run`, report every index the batch did not report as `Failed` after
     `runExportBatch` returns or throws. This is cheap, but it reports a repeated input as failed.

2. **The single export's unreadable-sidecar check reads the disk at export time instead of using
   what the session opened with (low–medium, correctness/design).** `exportPhotoImpl` calls
   `readSidecar(photo.path())` on the UI thread and refuses to export when it throws. That
   matches OQ2 only while the file on disk is the one the session opened. If the sidecar was
   unreadable at open and is fixed later, the check passes and the window's state (opened bare,
   without the edits) is exported silently. If it was readable at open and is damaged later, an
   export of complete in-memory edits is refused, and the message wrongly says "its edits are
   not applied". `ExportItem::document`'s contract ("the caller vouches for it") asks for the
   open-time fact. Options:
   - (a) record `Notice::SidecarUnreadable` when the window opens the photograph (the session or
     `open_` keeps a flag) and test that flag;
   - (b) keep the disk check, but word the message neutrally ("its sidecar cannot be read") and
     document the window of inconsistency.
   The message also duplicates core's wording ("its sidecar could not be read, so its edits are
   not applied") instead of reusing it.

3. **The OQ2 and close-path behaviour changes have no app-level tests (medium, tests).** The
   step's listed tests are all there and meaningful. Three things are still uncovered:
   - nothing tests the single export refusing a photograph whose sidecar is unreadable. This is
     the main user-visible behaviour change of the step. `test_MainWindowExport.cpp` has to stay
     unchanged, but a new case can still be added;
   - nothing tests a batch item without a document failing through the queue with
     `ExportProblem::SidecarUnreadable` and that error text in the tally details;
   - nothing tests the destructor path with a multi-file job: `stop_callback` cancels, and
     `report` drops the `Cancelled` results while stopping. "Destroying a queue with jobs
     pending" uses single-file jobs. The cancel test covers `cancelQueued` only.
   A test for finding 1, whichever option is chosen, belongs here too.

4. **Some of the summary wording changed and some branches are effectively dead (low, behaviour).**
   - "Exported %1 of %2 files" now uses `written + failed` as the denominator, where it used
     `total` (files queued). Today `ExportStatus::Cancelled` reaches the tally only after the
     Cancel button in `closeEvent`, when the window is already closing. The ", N cancelled" text
     and `ExportTally::cancelled` are therefore never seen. That is harmless, but consider
     dropping them or adding a one-line comment.
   - The new at-turn skip under Skip existing is counted in `skipped` with no detail line, while
     the enqueue-time `exists` pre-skip also stays. This is consistent with the plan, but the
     pre-skip is now redundant with core's at-turn check. Keeping it saves a queue round-trip, so
     this is a nit.
   - `TimingSpan("export", id)` now spans a whole job, not one file. Anyone reading traces of
     batch exports sees one long span. Consider a span per file in `report`/`onProgress`, or
     note the change.

5. **The single export passes no companions, so OQ1 does not cover it (low, question).** OQ1
   says "under every collision policy". The single export's item has `companions = {}`, so
   choosing the camera JPEG beside a RAW in the file dialog still replaces it after the
   overwrite confirmation, as before. The plan (#18) keeps only `isSameFile` for the single
   export, so this follows the plan. It is worth confirming with the user that OQ1 means the
   batch only. If not, fill `companions` from `filmStrip_->companionsOf(photo.path())`. Core
   then fails the file with `DestinationIsInput`, and the box would need app wording.

6. **Small over-engineering and naming (nit).**
   - `ExportQueue`'s `onProgress` constructor parameter is unused by the app: `MainWindow`
     passes none, and only the cancel test uses it, as a hook. The plan asked for it, so it can
     stay, but the header could say the app shows no per-file progress yet.
   - The null-spec branch in `run` builds fake `ExportFileResult`s for an impossible input. An
     assertion, or one `Failed` result per item via a small helper, would be enough.
   - `ExportResult` now mirrors most of `ExportFileResult` field by field (`resultOf`). Holding
     an `ExportFileResult file` plus `id` and `fallbackReason` would remove the duplication,
     at the cost of more churn in `MainWindow`.
   - `exportBatches_` still uses the old name for a map of `ExportTally`. Consider
     `exportTallies_`.

7. **Style (nit).** The includes are grouped and spelled correctly: `"LensSupport.h"` is private,
   and `<ExportBatch.h>`/`<Progress.h>` are public. `<stop_token>` was added where it is used, and
   the unused headers were dropped. The new briefs follow CLAUDE.md: verb forms for `resultOf`,
   noun forms for `ExportJob`/`ExportTally`/`ExportProgressCallback`. Everything stays in
   `arraw::app`. The core comment that replaces the A13 TODO records the decision correctly:
   core fails `IsInput`, and the app pre-skips it with the OQ1 wording.

Verdict: the queue and threading changes are correct. Finding 1 should be fixed before commit,
because a single symlinked or repeated primary leaves the app stuck on "Exporting…". Findings 2
and 3 should be decided (2) and added (3) in this step. The rest can wait.

## A13 — ExportQueue runs batches; MainWindow builds them (round 2)

Scope: `git diff HEAD` again (no untracked files). Since round 1, `ExportQueue` has gained a
per-job `onFinished` callback with the `dropped_`/`finishDropped` bookkeeping. `MainWindow`
gained `finishExport`, `unfinishedExports_` and the `exportTallies_` rename, plus an
`OpenPhoto::sidecarUnreadable` flag recorded through a local `SidecarWatch` at open, activate and
sidecar reload. New tests: five in `test_ExportQueue.cpp` and two in `test_MainWindowExport.cpp`
(the existing cases there are unchanged). I checked against plan A13, review resolution
#8/#17/#18 and OQ1/OQ2.

Status of the round-1 findings:
- 1, deduplicated input hangs the tally: **fixed** with option (a). `onFinished` comes after the
  job's last result. Both are queued to the window on the same thread, so they arrive in order.
  `finishExport` drops the names of files that never reported, shows the summary, and decides
  close-when-idle on `unfinishedExports_`. The throw path in `run` also finishes the job.
  Covered by the queue and window "listed twice" tests.
- 2, the single export reads the disk: **fixed** with option (a), the open-time flag. One edge
  case remains; see finding 1 below.
- 3, missing tests: **fixed** for the single-export refusal, the batch item with an unreadable
  sidecar, and the destructor with a multi-file job. The reload transitions are still untested
  (finding 2).
- 4, summary wording: a comment now explains the denominator, and `cancelled` stays. The
  per-job `TimingSpan` and the at-turn skip with no detail line are unchanged (nits, below).
- 5, companions in the single export: unchanged. It is still a question for the user.
- 6, naming and over-engineering: `exportTallies_` is renamed. `resultOf` and the null-spec
  branch stay (acceptable).

Threading and lifetime, checked again:
- `running_` is set together with the pop and cleared under `mutex_`. `cancel` outlives its
  `stop_callback`.
- `finishDropped` runs outside the lock, so a callback that calls back into the queue does not
  deadlock. The order is correct: the running job first, then the dropped jobs oldest first,
  then any job queued later.
- `cutOff` suppresses `finish` only when the destructor actually left files unexported. A stop
  that comes during the last file still finishes the job, which matches the header.
- No new lifetime hazards in the window: `finishExport` is posted with `this` as context, like
  `onResult`.

Findings, most severe first:

1. **A sidecar reload can set `sidecarUnreadable` even though the session is complete, and the
   comment there is wrong in that case (low–medium, correctness).** In `sidecarChangedOnDisk`,
   the first branch sets `open_->sidecarUnreadable = unreadable` whenever the re-read photograph
   equals `session.saved()`. If the sidecar is damaged on disk, `openDocument` returns the bare
   photograph. That photograph equals `saved()` whenever the saved state was already the default
   with no marks, for example a sidecar that held only snapshots, or a photograph the user is
   editing for the first time (unsaved). The flag then turns on and the single export is refused,
   although the session holds everything and the message says the photograph "could not be read
   when it was opened", which is false. The comment "The session holds what the sidecar now does"
   is only true when the sidecar is readable. Options:
   - (a) in that branch, only clear the flag (`if (!unreadable) open_->sidecarUnreadable = false;`).
     The flag then means "opened, or reloaded, without the saved edits";
   - (b) keep setting it, since the next save is refused anyway ("the writers refuse to replace a
     file they cannot read"), but fix the comment and word the refusal without "when it was
     opened".
   I lean to (a), because the flag's own brief promises "lacks the edits saved there".

2. **The flag's transitions are untested, and one queue test depends on a sleep (medium, tests).**
   - Nothing tests that fixing or deleting the sidecar outside the app clears the flag (reload
     branch, or the equal-state branch), or that a reload into a damaged sidecar sets it. These
     paths decide whether a user can ever export the photograph again without reopening it. Two
     window cases would pin them, using `sidecarChangedOnDisk` as the strip's watcher triggers it.
   - "Destroying the queue during a job reports neither the files it cut off nor the end" relies
     on `sleep_for(200ms)`: the destructor must call `request_stop` before the worker reaches
     file 1. Under load the worker can go first, write `b.png` and fail the check. The `destroyer`
     thread is joined at once and adds nothing. Options:
     - (a) hold the worker in `onProgress` of index 1 instead, and wait there until a flag set
       just before `queue.reset()`, still with a short sleep, but the window is then much smaller;
     - (b) accept it and tag the test `[!mayfail]`, or comment on the timing assumption;
     - (c) add a test-only hook. Not worth it for one test.

3. **A job that ends without reporting its only file leaves the status line on "Exporting…" and
   says nothing (low, correctness).** This is the throw path in `run` (practically `bad_alloc`)
   for a single export: `finishExport` erases the name, but the window neither clears nor
   refreshes the permanent `showMessage(text)` from `showExportProgress`, and the user sees no
   failure. The same stale text shows briefly when the last unreported name of a batch is
   dropped; the summary then replaces it. Fix: at the end of `finishExport`, call
   `showExportProgress()`, and clear the status line when `exportNames_` is empty and no summary
   was shown. Optionally, warn when a single export's name is erased without a result
   ("the export ended without a result").

4. **There are now three copies of the same "note an unreadable sidecar" log (low, style/reuse).**
   They are `cli::SidecarWatch` (`src/cli/SidecarWatch.h`), the `TeeLog` in core
   (`ExportBatch.cpp`) and the new anonymous `SidecarWatch` in `MainWindow.cpp`. The app's copy
   is a verbatim duplicate of the CLI's. Options:
   - (a) move `SidecarWatch` to a public header (`Diagnostics.h`, or a small `SidecarWatch.h` in
     `include/`), and use it from the CLI and the app, and as the base of `TeeLog`;
   - (b) have `openDocument` report the fact in `OpenDocument` (`bool sidecarUnreadable`). This
     also gives `ExportItem::document` a field core can check itself, so OQ2 would be enforced in
     one place instead of the app vouching for it;
   - (c) keep the copies and accept the duplication.
   (b) is the cleaner design but touches the public API. (a) is mechanical.
   Also, `MainWindow.cpp` uses `DiagnosticLog`, `Diagnostic` and `Notice` directly but does not
   include `<Diagnostics.h>`; it gets them only transitively.

5. **The repeated input is invisible to the user (nit, behaviour).** Two selected entries that
   resolve to one file give "Exported 1 of 1 files" with no detail line, and the window test pins
   that. Until the job finishes, the never-reporting name also inflates the progress text by one
   ("(N more)"). Consider counting it as skipped, with "listed twice" in the details, when
   `finishExport` drops leftover names of a tally job. The leftover count is the size of the
   `erase_if` result.

6. **Nits.**
   - The refusal text "its saved edits are not in this export" describes an export that does not
     happen. Better: "…so it is not exported: its saved edits are missing."
   - `ExportQueue`'s constructor now takes seven positional parameters, and callers write
     `{}, {}, currentDeviceEnvironment(), {}, onFinished`. A small `ExportQueue::Callbacks
     {onResult, onProgress, onFinished}` struct would read better. It is optional, and the plan
     did not ask for it.
   - Still from round 1: one `TimingSpan("export", id)` covers a whole job, and the at-turn skip
     under Skip existing gets no detail line.
   - Still from round 1: the single export passes no companions, so OQ1 ("under every collision
     policy") does not cover it. Confirm that with the user.

Style: the includes are grouped and spelled correctly (`<set>` was added to `MainWindow.h`;
`<Diagnostics.h>` is missing, see 4). The briefs follow CLAUDE.md:
- verb forms: `finish`, `finishDropped`, `finishExport`;
- noun forms: `ExportFinishedCallback`, `ExportTally`;
- the boolean `sidecarUnreadable` uses "Whether".

Everything is in `arraw::app`. The core change is comment-only and records the OQ1 split
correctly.

Verdict: round 1's blocking finding is fixed correctly, and the queue's finish semantics are
sound and well tested. A13 can be committed. Fix 1 and 3 first, because each is a few lines; add
the reload tests from 2; decide 4 (b) or (a) in a follow-up.

## A13 — ExportQueue runs batches; MainWindow builds them (round 3)

Scope: `git diff HEAD` (no untracked files), the same files as round 2. Since round 2 the
equal-state reload branch only clears `sidecarUnreadable`, and `finishExport` clears or refreshes
the status line when a single export ends without a result. `MainWindow.cpp` now includes
`<Diagnostics.h>`. Two window tests cover the reload transitions, and the destructor test holds
the worker in `onResult` instead of sleeping blindly. I checked against plan A13, review
resolution #8/#17/#18 and OQ1/OQ2 again.

Status of the round-2 findings:
- 1, a damaged sidecar re-read as the saved state sets the flag: **fixed** with option (a), and
  pinned by "A sidecar damaged on disk under unsaved edits does not refuse the export".
- 2, untested transitions and the sleep: **partly fixed.** The clearing case (sidecar removed) is
  tested. The destructor test still sleeps, but only after the destructor is known to be
  imminent, and a comment states the assumption. That is acceptable. Some transitions are still
  untested (finding 2).
- 3, the stale "Exporting…" line: **fixed** in `finishExport`.
- 4, three copies of `SidecarWatch`: the include is fixed, the duplication stays (finding 4).
- 5 and 6: unchanged nits (finding 4).

Threading and lifetime, checked again: no changes in `ExportQueue` since round 2. `running_` is
set with the pop and cleared under the lock. The `stop_callback` dies before `cancel`.
`finishDropped` runs outside the lock. `cutOff` suppresses `finish` only when the destructor
left files unexported. In the window, `finishExport` is posted with `this` as context after the
job's last result, so the two arrive in order. The Cancel path in `closeEvent` no longer guesses
which names were dropped. Every job now finishes, and finishing forgets it. That is simpler and
correct.

Findings, most severe first:

1. **A reload into a damaged sidecar, with a clean session, sets the flag, and the refusal then
   says the sidecar "could not be read when it was opened", which is false (low, correctness/
   wording).** If the saved state is not the default and the sidecar is damaged on disk, the
   re-read bare photograph differs from `saved()`. With no unsaved edits, the reload branch then
   replaces the session with the bare photograph and sets `sidecarUnreadable = unreadable`
   (true). Replacing a good session with a damaged read is older behaviour, not A13's. But A13
   now turns it into a refused export whose message names the wrong moment. Options:
   - (a) word the refusal without the moment: "Its sidecar cannot be read, so its saved edits are
     missing…". This takes one line plus the test string;
   - (b) skip the reload when `unreadable` is true: keep the session, which still holds the saved
     edits, leave the flag alone and show "The sidecar of %1 cannot be read; the open settings are
     kept." The flag would then be set only at open. This changes pre-existing reload behaviour,
     so ask the user first.
   I would do (a) now and propose (b) to the user.

2. **The flag's remaining transitions are untested (low, tests).**
   - Nothing covers the reload that **sets** the flag (finding 1's path).
   - Nothing covers the reload branch **clearing** it with a repaired sidecar that has real
     edits. "A sidecar made readable on disk lifts the refusal" removes the sidecar instead, so
     it goes through the equal-state branch. The title says more than the test does. Either
     rename it ("A sidecar removed on disk…"), or write a valid sidecar with, for example,
     exposure +1. That goes through the reload branch and also checks that the export then
     carries the repaired edits.
   - A design point to confirm, not a bug: when the photograph opened with a damaged sidecar and
     has unsaved edits, repairing the sidecar keeps the edits and the flag. The export stays
     refused, and the only way out the message offers, reopening, discards those edits. That is
     consistent with OQ2, but harsh. A sentence in the message ("save your edits first" does not
     work, since the writers refuse) or a test pinning it would make the choice explicit.

3. **The destructor test is still timing-dependent (low, tests).** It holds the worker until
   just before `queue.reset()` and then sleeps 200 ms, so it fails only if the destructor needs
   more than 200 ms to reach `request_stop`. That is acceptable and documented in the test. Tag
   it `[.][timing]` only if it ever flakes in CI.

4. **Carried nits (unchanged since rounds 1–2).**
   - `SidecarWatch` exists three times (`src/cli/SidecarWatch.h`, the `TeeLog` in core, and
     `MainWindow.cpp`). Round 2's options (a) move to a public header, or (b)
     `OpenDocument::sidecarUnreadable`, still apply. (b) would also let core enforce OQ2 itself
     instead of trusting `ExportItem::document`.
   - A photograph listed twice gives "Exported 1 of 1 files" with no detail line, and the new
     window test pins that wording. If it should later be counted as skipped ("listed twice"),
     that test has to change. `finishExport` already has the count (`unreported`).
   - A file skipped at its turn under Skip existing is counted with no detail line.
   - One `TimingSpan("export", id)` covers a whole job.
   - The single export passes no `companions`, so OQ1 ("under every collision policy") does not
     cover it. Confirm with the user that OQ1 means the batch.
   - `ExportQueue`'s seven positional constructor parameters (`{}, {}, env, {}, onFinished`).

5. **Small style and cleanup (nit).**
   - `ExportQueue.cpp` still includes `<exception>`, but nothing in it uses it any more
     (`catch (...)` only).
   - The null-spec branch in `ExportQueue::run` leaves `failed.destination` empty, so such a
     result has an empty `path`. In a tally its detail line would read ": No export settings".
     This cannot happen from the app. Copy `items[i].destination` if the branch stays.
   - "A photograph opened with an unreadable sidecar refuses its export" finds the action with
     its own `findChildren` loop, and also duplicates the modal-polling code. The helpers
     `readyExportAction`/`exportOpened` defined just below do the same work. Move the helpers
     above it and reuse them.
   - Briefs, includes and the namespace otherwise follow CLAUDE.md: `<Diagnostics.h>` is public
     and angle-bracketed, `SidecarWatch::unreadable` is a "Whether" boolean, and
     `showPhoto`'s new parameter is documented.

Behaviour against the plan: the single export is a batch of one with `Overwrite`, the window's
pixels and the `isSameFile` check. The batch is one job, with destinations from the preflight
and `Overwrite`/`Skip` from the prompt. Items keep their companions (OQ1), and items without a
document fail on an unreadable sidecar in core (OQ2). The existing cases in
`test_MainWindowExport.cpp` are unchanged, and only additions were made. The only behaviour
changes are those the plan allows: OQ1, OQ2 and the at-turn check under Skip existing.

Verdict: no blocking issues remain. A13 can be committed. Before committing, fix the refusal
wording (1a), and rename or strengthen the "made readable" test (2). Bring 1(b) and the OQ1
single-export question to the user.

## A14 — Docs for step (b) (round 1)

Scope: `git diff HEAD` (ADR 017, ADR 062, `docs/development.md`, `docs/ideas/architecture-roadmap.md`;
no untracked files). Docs only; no code changed. Checked against the code as built.

1. **Medium — ADR 062 is marked "accepted with amendments" but the amendments do not record how
   the code differs from the ADR.** The A14 entry says "its amendments record any signature
   changes", and the acceptance criterion is "docs consistent with the code as built". These
   are still wrong:
   - §5 "Problems are structured" lists "read by the batch" (no such value) and leaves out
     `ExportProblem::MetadataUnwritable` (`include/ExportBatch.h:167`, used at
     `src/core/ExportBatch.cpp:221` and `src/cli/ExportCommand.cpp:1106`). `PreflightState::Duplicate`
     is not mentioned at all.
   - Consequences says "`cli::passesFilter` becomes `passesMarksFilter`". `cli::passesFilter` still
     exists as a wrapper (`src/cli/ShotInputs.h:64`, called at `src/cli/InfoCommand.cpp:977`).
   - §1/§2 leave out the `subject` parameter of `Renderer::develop` and the observer's
     `(DeviceProblem, subject)` signature (`include/Renderer.h:58`, `:94`).
   - Consequences says `ExportQueue` takes "a `DevicePolicy` and a `RenderDeviceFactory`". It also
     takes `LensDatabaseSource`, `DeviceEnvironment`, `onProgress` and `onFinished`
     (`src/app/ExportQueue.h:101`).
   - §4 says `prepare()` "logs which device is used". It returns a `RenderStatus`, and the CLI does
     the logging.
   Fix: fix these points in place, or add them as signature bullets under "Amendments".

2. **Low — The amendments say they come from the user, but two of them do not.** The heading
   "Amendments (user's answers, 2026-12-19)" covers four bullets. Only companions and the
   unreadable sidecar are user answers (plan, "Open questions — answered"). The Python deferral
   is review finding 19, and the app-only alias is the architect's own call (plan line 715).
   Retitle the heading to "Amendments (2026-12-19)" and give each bullet its source, so the user's
   authority is not cited for decisions the user did not make.

3. **Low — A Consequences bullet in ADR 062 still reads as undecided.** "Possible behaviour changes
   in the app, decided by the user in the plan's open questions: …" Both are now decided. Say
   "Behaviour changes in the app (user, 2026-12-19): …" or point to the Amendments.

4. **Low — The roadmap (b) list still gives Python as part of the restructuring.** The bullet
   "**Python gets GPU export through it,** under the decision above." is unchanged. Only the new
   Status paragraph below it says Python is deferred. That is consistent, but a reader of the list
   alone is misled. Add "(deferred)" to the bullet. Also, the new ADR 062 link line in that
   section runs well past the 100-column width the surrounding prose keeps.

5. **Nit — Stale references outside the A14 file list (follow-up, not blocking):**
   - `tests/test_MainWindowMasks.cpp:713` and `:1720` still recommend the deprecated
     `ARRAW_PREVIEW_DEVICE=cpu` in comments. `ARRAW_DISABLE_GPU=1` is now the documented switch.
   - `docs/ideas/export-batch-plan.md:3` still says "Status: proposed".
   - The plan's API sketch (`:241`, `:245`) shows `const RenderStatus& prepare()` and `status()`,
     which do not exist.

6. **OK:**
   - README is on the A14 list but was not touched. It needs no change: lines 74–93 and 156 already
     describe `ARRAW_DISABLE_GPU` for every front end and the alias as app-only and deprecated.
   - The ADR 017 note matches `RenderDevice.h`/`Renderer.h` and the CLI tests
     (`test_Cli.cpp:1225`).
   - The `development.md` section is correct. Identifiers checked: `DevicePolicy`,
     `RenderDeviceFactory`, `runExportBatch`, `ARRAW_DISABLE_GPU` in core, the alias in
     `src/app/AppSettings.h` only.
   - Roadmap (b) is correctly left open for Python.
   - No CLAUDE.md code-style issues apply (docs only).

## A14 — Docs for step (b) (round 2)

Scope: `git diff HEAD` (ADR 017, ADR 062, `docs/development.md`, `docs/ideas/architecture-roadmap.md`,
`docs/ideas/export-batch-plan.md`; no untracked files). Docs only. Every claim in the new text was
checked against the code.

Round 1 status: 1 fixed (signature bullets under "Amendments"), 2 fixed (heading retitled, a
source on each bullet), 3 fixed, 4 fixed ("(deferred)" added, link line wrapped). 5 is partly
fixed: the plan's status line and the `prepare()`/`status()` sketch are corrected, and the test
comments remain (see 3 below).

1. **Low — The amendments sit beside the stale text instead of replacing it, and the sentence
   that says which wins is unclear.** §4 (`062:95`) still says `prepare()` "logs which device is
   used". §5 (`062:148`) still lists "read by the batch". Only the Amendments correct them.
   Their lead sentence, "Where a bullet corrects a section above, the code is the authority",
   does not say that the amendment overrides the section, which is what a reader needs. Fix:
   reword it to "Where a bullet contradicts a section above, the bullet wins (it matches the
   code)." Or edit §4 and §5 in place in two short edits.
2. **Nit — The plan still calls the ADR a draft.** `export-batch-plan.md:5` says "Decision
   record (draft):", but the ADR is now "accepted with amendments" and the plan's status line just
   above says it is implemented. Drop "(draft)".
3. **Nit (carried from round 1, outside the A14 file list) — Test comments still recommend the
   deprecated alias.** `tests/test_MainWindowMasks.cpp:713` and `:1720` say
   `ARRAW_PREVIEW_DEVICE=cpu` keeps the GPU out. A follow-up could switch them to
   `ARRAW_DISABLE_GPU=1`. This does not block.
4. **Nit — A line-number citation will go stale.** The alias amendment cites "plan line ~715".
   The text is at `export-batch-plan.md:714`, under "Review resolution" ("Open questions resolved
   by the architect"). Cite the section name instead.
5. **Nit — Line width.** The new ADR 062 lines 5 (104 columns) and 205 (130 columns, the
   `ExportQueue` bullet) exceed the 100-column wrap the surrounding prose keeps.
6. **OK, verified:**
   - `ExportProblem`'s eight values and their order match `include/ExportBatch.h:160`.
   - `PreflightState` {Ready, Exists, IsInput, Duplicate} matches `:60`.
   - `[[nodiscard]] RenderStatus prepare()` matches `include/Renderer.h:76`, and `Renderer` has
     no `status()`.
   - The observer's `(const DeviceProblem&, const std::filesystem::path& subject)` matches `:58`.
   - The `ExportQueue` constructor parameters match `src/app/ExportQueue.h:101`.
   - `PreviewRenderer` calls `openRenderDevice` (`PreviewRenderer.cpp:247`), as ADR 017's note
     says.
   - `ARRAW_DISABLE_GPU` is read through `include/RenderDevice.h`.
   - The alias is attributed to the architect, which is correct (plan, "Review resolution"), and
     the Python deferral to review finding 19, also correct.
   - Roadmap (b) is left open for Python. README needs no change.
   - The behaviour stated as changed (companions, unreadable sidecar) is exactly what the user's
     answers allow. No CLAUDE.md code-style issues apply.

Verdict: A14 can be committed. Findings 1, 2 and 4 are one-line edits worth making first.

## A14 — Docs for step (b) (round 3)

Scope: `git diff HEAD` (ADR 017, ADR 062, `docs/development.md`, `docs/ideas/architecture-roadmap.md`,
`docs/ideas/export-batch-plan.md`; no untracked files). Docs only. The new text was checked
against the code again.

Round 2 status: 1 fixed (§4 and §5 of ADR 062 edited in place, and the lead sentence now reads
"the bullet wins (it matches the code)"). 2 fixed ("(draft)" dropped). 4 fixed (now cites
"Review resolution"). 5 fixed in ADR 062. 3 remains, outside the file list (see 4 below).

1. **Low — `development.md` says something about the tests that is not true.** The new section
   says "`ARRAW_DISABLE_GPU=1` forces the CPU in the CLI, the app and the tests". The GPU test
   binary chooses its backend from `ARRAW_TEST_GPU_BACKEND` (`tests/gpu/GpuTesting.cpp:50`) and
   never reads `ARRAW_DISABLE_GPU`. Unit tests pass an explicit `DeviceEnvironment`
   (`tests/test_AppSettings.cpp:150` and following) rather than reading the process environment,
   which is what ADR 062 §3 intends. A developer who sets the variable to keep the GPU out of a
   test run will still get the GPU. Fix: drop "and the tests". Or write: "tests pass a
   `DeviceEnvironment` instead of setting it".
2. **Nit — Line width.** `docs/development.md:29` is 117 columns (the ADR link) and
   `export-batch-plan.md:3` is 104. Both are past the 100-column wrap the prose keeps. Wrapping
   them is cosmetic.
3. **Nit — Stale details in the plan's step text (historical, optional).** `export-batch-plan.md:577`
   still says `cli::passesFilter` "moves to core … `ShotInputs` calls it". `:152` cites
   `src/cli/ShotInputs.h:73`, but the function is now at `:64`–`:71`. ADR 062 has the correct
   version (the wrapper stays). The plan is a record of intent, so leaving it is fine. A
   "(as built: the wrapper stays)" note would stop readers tripping over it.
4. **Nit (carried, outside the A14 file list) — Test comments still recommend the deprecated
   alias.** `tests/test_MainWindowMasks.cpp:713` and `:1720`. This does not block.
5. **OK, verified:**
   - ADR 062 §4 now matches `include/Renderer.h:76` (`[[nodiscard]] RenderStatus prepare()`, no
     logging, no `status()`).
   - §5's problem list matches `include/ExportBatch.h:160`.
   - The Consequences bullets on `passesMarksFilter`/`cli::passesFilter` and the `ExportQueue`
     constructor match `include/MarksFilter.h:60`, `src/cli/ShotInputs.h:71` and
     `src/app/ExportQueue.h:101`.
   - The ADR 017 note matches `src/core/Renderer.cpp:29`, `src/app/PreviewRenderer.cpp:247` and
     `include/RenderDevice.h:46`/`:60`.
   - Roadmap (b) is left open for Python, consistent with plan row 19 and line 39.
   - README needs no change (lines 74–93 and 156 already describe both variables).
   - The only behaviour changes recorded are companions and the unreadable sidecar, which the
     user's answers allow.
   - No code changed, so no CLAUDE.md code-style issues apply.

Verdict: A14 can be committed once finding 1 is fixed (a one-word edit). The rest are optional.
