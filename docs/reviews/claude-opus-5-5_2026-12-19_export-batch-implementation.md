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
