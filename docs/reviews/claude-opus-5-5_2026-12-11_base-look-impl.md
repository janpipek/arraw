# Review: Base Look implementation (ADR 060)

Reviewer: claude-opus-5-5, 2026-12-11.
Subject: worktree `/workspace/.claude/worktrees/base-look`, branch `base-look-impl`. The changes are
uncommitted and sit on `base-look-study` (c7e236a): 55 modified files (+1072/−130) and 6 new ones.
Spec: ADR 060 (accepted), including every "Decided" and "Deferred" section. The Standard look is
fixed by the 2026-12-10 fit review. ADR 061 is out of scope.

## Verdict

**Ready to commit once the ADR annotations are done. No blocking defects.** Every requirement of
ADR 060 that this change owns is implemented, and the core ones are verified independently of the
implementers' tests:

- Linear is bit-identical: the CPU render digest matches exactly, and real RAW exports are
  byte-identical.
- Standard matches the fit review's proxy to 0.002 L\* rms or better, and it reproduces the review's
  camera numbers exactly.
- The pivot is `P = L(greyPivot)`.
- The GPU mirrors the CPU.

The findings below are one ADR obligation that is still open (M1), one API point that goes against
ADR 060 §7 (M2), and some small issues: UX, test strength and stale text.

## What I ran (not taken from the reports)

| Check | Result |
|---|---|
| `just build` (`ARRAW_BUILD_PREFIX=container-`) | builds, nothing stale |
| `arraw-tests` | **pass**, 2071 cases, 6 241 318 assertions |
| `arraw-widget-tests` | **pass**, 405 cases. The known flakes did not fire |
| `arraw-gpu-tests` (lavapipe) | **pass**, 184 cases |
| `just py-test` | **pass**, 813 passed, 2 skipped |
| `just format-check` / `just format` | clean; `just format` changed nothing |
| **CPU render digest**, base c7e236a against the worktree. I built the base's `arraw-tests` from a `git archive` in the scratchpad and ran `[.digest]` with `ARRAW_DIGEST_OUT` on both | **identical**, 4040 of 4040 lines |
| **Linear on real RAWs**: base `arraw-cli` against the new one with `--base-look linear`, `--contrast 40 --shadows 20`, 16-bit TIFF at 1024 px, CPU. Shots: A6400 DSC03443, \_XYZ9799, \_DSC2359; A6700 \_A671547 | **byte-identical pixels**, 4 of 4 |
| **Standard against the fit review's proxy** (`--base-look linear --exposure 1.83 --tone-curve-luma '0,0;0.3,0.165;0.6,0.512;1,0.912'`), same 4 shots | rms ΔL\* 0.0017 / 0.0002 / 0.0000 / 0.0000; bias ≈ 0; worst pixel 3.8/255 (DSC03443, deep shadows, where the luma curve's ratio floor differs) |
| **Standard against the camera previews** (`cli_check.py` on all 7 Sony shots, rendered through the real `baseLook` path) | A6400 **1.70 rms / +0.76 bias**, A6700 **1.81 / −0.22**. These are exactly the fit review's proxy numbers, so ADR §4 step 4 is now closed on the real code path |
| GPU against CPU export of Standard, A6700 \_A671547 (`--device gpu --allow-software`) | max 1/65535, rms ΔL\* 0.0001 |
| E5 on the real path: Contrast ±50 under Standard, median L\* shift | DSC03443 −3.1/+2.9 (low-key, median L\* 12.6, far below P ≈ L\* 37); \_XYZ9799 −1.1/+0.95; \_A671547 −1.3/+1.1. This matches the review's "about ±1.2" for ordinary scenes |

The renders and scripts are in the session scratchpad. None are kept in the repository.

## ADR 060 requirement by requirement

| Requirement | Status | Evidence |
|---|---|---|
| §1 names: `BaseLookId`, `baseLook`, `--base-look`, `base_look`; no clash with `CopiedSettings` | ✔ | nothing from the earlier rename was touched |
| §2a baseline is a gain composed into `toWorking`; Linear does no multiply | ✔ | `ProcessingPlan.cpp` `applyBaseLook`: `if (look.baselineEv != 0)`, so Linear's matrix is untouched (digest identical) |
| §2b order `toPerceptual → L → Contrast → windows → toLinear` | ✔ | `TonePlan.h` `shapeLuminance`; `develop.frag` `shapeLuminance` |
| §2b pivot `P = L(greyPivot)` (amended), Linear's pivot is the constant | ✔ | `applyBaseLook` sets `contrastPivot = evaluateCurve(baseCurve, greyPivot)` only when the curve is active. P ≈ 0.341 (L\* ≈ 37), which I checked by hand with Fritsch–Carlson. Test "Contrast leaves the look's image of grey where it was" covers ±100 under both looks |
| §2c L(0)=0, slope at 1 positive, no shoulder term, Filmic Highlights stays 25 | ✔ | the shoulder is untouched. Hand FC: secants 0.55 / 1.157 / 1.0, tangents 0.55 / 0.853 / 1.078 / 1.0, no limiting, so the end slope is exactly 1 (no kink). Pinned by "Standard's curve meets the continuation above 1 without a kink" through `curvePlanFor` |
| §2d no colour term | ✔ | none |
| §2e tap includes the look; `curveInputFieldsOf` ties it | ✔ | `PointwisePlan.h` `curveInputFieldsOf` now carries `plan.baseCurve` |
| §2e masks: `amountsAt` uses the pivot | ✔ | CPU `contrastScaleFor(slope, tone.contrastPivot)`; shader `pow0(plan.contrastPivot, …)`. Test "A mask of k on g …" plus the GPU test "local Contrast pivots on the look's image of grey" |
| §3 the plan holds numbers, not the id | ✔ | `PointwisePlan::baseCurve` (`CurvePlan`), `TonePlan::contrastPivot`, scaled `toWorking`. No id in the plan. Field pins are 8 and 9 |
| §3 checkpoints: `Stage::Pointwise`, resume before Pointwise | ✔ | descriptor row; test "A look change shares the plan before Pointwise" (`prefixMatches(…, Stage::Spots)`) |
| §3 caches: `developedKey` gains `baseLook` | ✔ | `settingsDocumentHead` writes every descriptor key, so the thumbnail and snapshot-thumbnail keys both change. Every developed thumbnail is regenerated once, as the ADR expects |
| §3 GPU: row 1 of a 1024x2 texture, a flag, a pivot uniform, `AfterBaseLook` probe | ✔ | see "GPU mirror" below |
| §4 catalogue private, at most 16 points, `curvePlanFor`, two looks, immutability pin to 1e-6 | ✔ | `src/core/BaseLooks.cpp`; `BaseLookCatalogue.h`; test "A shipped look never changes" (14 samples plus the baseline) |
| §5 leaf of Tone, string codec, `CopySection::BaseLook` appended, RawOnly, Pointwise | ✔ | `SettingDescriptors.h`; test "The setting is a Tone leaf of a RAW …" |
| §5 descriptor default `linear`; `defaultStateFor(raw)` gives `standard`; v1–v3 read as Linear; marks-only and no sidecar give Standard; Reset gives Standard; `DevelopState{}` is Linear | ✔ | `DevelopState.cpp`; tests in `test_BaseLooks.cpp`. A marks-only sidecar gives `state == nullopt`, so `ThumbnailWorker::thumbnailState` also falls back to `defaultStateFor` (thumbnail and editor agree) |
| §5 sidecar v4 with frozen fixtures | ✔ | `sidecarVersion = 4`; `tests/fixtures/sidecars/v4/{complete,marks-only}.xmp`. v4 `complete.xmp` differs from v3 only by `arraw:baseLook` |
| §5 unknown id: notice, family fallback, token kept and written back | ✔ | `SettingCodec.cpp` decode; `resolveBaseLook`; sidecar round-trip test with `standard-9` |
| §5 CLI unknown id is a usage error | ✔ | `ExportCommand.cpp`; see L2 for superseded ids |
| §6 in `defaultCopySections`, skipped RAW↔non-RAW, migration key | ✔ | `Edits.h`, `CopySections.cpp`, `sectionApplies` |
| §7 `BaseLookInfo`, `baseLooks()`, `linearBaseLook`, `defaultBaseLook()`; definitions private | **partly**, see M2 | `include/BaseLooks.h` also exports `baseLookCurve()` |
| §7 CLI `--help` lists offered ids; `info` prints the name and marks a superseded look | ✔ (superseded mark untestable today) | `InfoCommand.cpp` `baseLookNote` |
| §7 Python `settings.base_look`, `with_(base_look=…)`, `base_looks()` | ✔ | `BindSettings.cpp`, `PyBindings.h` caster |
| §8 every listed test | ✔ | all present. The frozen-sidecar render test is weak (L5), but the digest and my old/new renders cover it |
| Decided: overlay in the curve editor | ✔ | `CurveEditor::setBaseCurve`, dashed, luma only |
| Decided: RAW-only, non-RAW postponed | ✔ | the plan checks `CameraNative`; the panel row is hidden when `!raw`, which is the same test because `ColorEncoding` has only two alternatives |
| Deferred: Match Camera constraints | ✔ | `BaseLookDefinition` is a value type apart from the lookup; the panel, CLI and Python iterate `baseLooks()`; the token stays extensible |
| Out of scope: DNG `BaselineExposure`, per-model baselines, makernote, EXIF compensation, ADR 061 | ✔ | none of them touched |
| Consequences: annotate ADRs 010, 011, 013, 019, 033, 044, 049, 051 | **✘**, see M1 | |
| E4 (CPU cost) | not measured | see L8 |

### GPU mirror (read side by side)

- **Uniform block.** `GpuPointwiseBlock` puts `uint baseCurve` at 132 and `float contrastPivot` at 136,
  with one padding word at 140 and `hueShift` still at 144. The `sizeof` is still 2256. The GLSL
  `Pointwise` block declares `baseCurve` and `contrastPivot` after `curvesBlue`, and std140 aligns
  `vec4 hueShift[2]` to 144 by itself. The `static_assert`s and `test_GpuShaderLayout` were updated
  member by member.
- **Curve table.** `packToneCurves` writes the base table into texel `(i, 1).r`, and the shader's
  `curveEntry(i, 4)` reads it with `texelFetch(…, ivec2(i, 1))`. `evaluateCurve` was moved, not
  changed: it is still the CPU's `evaluateCurve`, including `!(x > 0)` returning `table[0]` and the
  slope-1 continuation.
- **Base curve.** `shapeLuminance` applies the base curve under `plan.baseCurve != 0u` before the
  Contrast `pow0`. The global `contrastScale` comes from the CPU plan, and the local path uses
  `plan.contrastPivot`.
- **Upload.** `needsTable` uploads the table whenever the base curve is active and the probe reads
  it (`probeReadsBaseCurve`: true from `AfterBaseLook` on). So a Standard render never samples the
  source image as its curve table.
- **`AfterBaseLook` probe.** The shader builds a neutral `TonePlan` with `shapesTone = baseCurve`.
  The CPU's `developToBaseLook` returns the colour untouched when the curve is inactive. The two are
  equivalent.

The GPU export I measured agrees to 1/65535.

### Bypass hunt (what tests would not catch)

- **No second path builds a `PointwisePlan`.** Every render goes through `planFor`: the preview,
  the curve histogram, the thumbnails, snapshot thumbnails, CLI, Python and GPU. `tonePlanFor` and
  `shapeTone` have no callers outside the plan and chain.
- **Thumbnail keys** come from `settingsToJson`, which writes every key, so no cache is keyed
  without `baseLook`.
- **Non-RAW files.** JPEG and PNG get Linear from `defaultStateFor`. A pasted look is skipped. A
  stale `baseLook` in a picture's sidecar is ignored by the plan.
- **Sidecars from other editors** (no arraw keys) give `state == nullopt`, so they start on
  Standard, which is correct. A sidecar written for a RAW with no explicit look records `standard`,
  because the state came from `defaultStateFor`. A PNG's sidecar records `linear`, which is harmless.
- **`toWorking` is used only by the chain.** Denoise and Presence read the as-shot row, so the
  baseline does not leak into noise reduction or the Presence context. This is ADR §2a's claim, and
  I checked it in `Denoise.cpp` and `ProcessingPlan.h`.

## Findings, by severity

### M1 (medium, process): the ADR annotations that ADR 060 requires are missing

ADR 060's "Consequences" list ADRs to annotate *on acceptance*: 010, 013 (the default now has a
toe and an S, and Linear keeps the neutral), 011, 033 (new order, tap includes the look), 019, 051
(key and v4), 044 (look is global) and 049 (token rule reused). None is done. ADR 033:134 still says
"one 1024x1 RGBA32F texture". This is documentation, but these ADRs are where a later reader will
look.

**Options:** (a) do it in the same commit (preferred; it is small); (b) do it in a follow-up docs
commit, recorded in `docs/todo.md`.

### M2 (medium, API): `arraw::baseLookCurve()` makes a look's curve public, against ADR 060 §7

`include/BaseLooks.h` adds `ToneCurve baseLookCurve(std::string_view id)`, which stage 4 added for
the overlay. ADR §7 says "The definitions stay private, so ADR 018 binds ids and names only." Once
it is in `include/`, the curve of every shipped look becomes API that later builds must keep. That
matters for Match Camera, where a fitted curve might not be a `ToneCurve` of catalogue points.

**Options:**

- (a) The app includes the private `"BaseLookCatalogue.h"` and calls `resolveBaseLook(id).definition->curve`.
  CLAUDE.md allows a component's private header in another component, and this removes the public
  function. Preferred.
- (b) Keep the function and amend ADR §7 to say the curve is public for display. Decide that
  explicitly.

`maximumBaseLookIdLength` and `isWellFormedBaseLookId` are also additions beyond §7, but they are
harmless (form rules, not definitions).

### L1 (low, UX): a look change appears in History as "Tone"

`HistoryModel.cpp` `wordSingle` looks up `presentationOf("baseLook")`, which throws `out_of_range`
because `SettingPresentation.cpp` has no row for it. The step is then named after the group,
"Tone". Every other single-setting edit reads "Exposure +0.50" and so on. Suggestion: add a
presentation row ("Base look"), and word the step as "Base look: Standard".

### L2 (low): `--base-look` refuses a known but superseded id

`ExportCommand.cpp` accepts only `info.id == id && info.offered`. ADR §5 makes only an *unknown* id
a usage error. A superseded look stays resolvable and should be reachable from the command line, for
example to re-export an old edit with `--no-sidecar`. Suggestion: accept every known id and list
only the offered ones in `--help` and in the error. Separately, the flag is written by hand rather
than coming from the descriptor, as §7 says. That is acceptable, because the descriptor has no
choice list for a string kind, but say so in a comment.

### L3 (low): Python silently accepts a well-formed unknown id

`Photo.with_(base_look="vivid")` is accepted. It renders as Standard with no notice, because the
notice is raised only when decoding a document. In a script, a typo is silent. Malformed ids
(`"Vivid"`) are refused by `Photo.with_` and `develop`, consistently with other fields.

**Options:**

- (a) `withValue` refuses an id the build does not know. Keeping unknown ids is for documents, not
  for interactive input, which is ADR §5's rule for the CLI.
- (b) Python emits a `warnings.warn`.
- (c) Accept the behaviour and document it.

### L4 (low, trap): the 2-argument `shapeTone(tone, colour)` overload drops the look silently

`TonePlan.h` keeps `shapeTone(const TonePlan&, Colour)`, which passes an empty `CurvePlan`. No
production code calls it, but five tests do (`test_Sample.cpp:121`, `test_ToneCurve.cpp:87,392`,
`test_ColorAdjustments.cpp:349`, `test_GpuPointwise.cpp:1007`). Each builds an "expected" chain
that would be wrong under Standard. They pass only because their states are Linear. Suggestion:
remove the overload and pass `plan.pointwise.baseCurve` in those tests, so that a future Standard
state in them cannot pass for the wrong reason.

### L5 (low, test strength)

- **"The frozen sidecars of earlier versions render as Linear"** (`test_BaseLookRender.cpp:108`)
  compares a plan with a plan built from the same state with the token re-set to `linear`, which it
  already was. That part is a tautology; the real check is the `REQUIRE(token == linearBaseLook)`.
  Bit-identity is shown by the digest (verified here), not by this test. Suggestion: compare against
  `planFor` of the same state with `baseLook` removed, or render and compare with a stored digest
  line.
- **"Exposure reaches the exported pixels"** (`test_Cli.cpp:744`) was changed from −1 EV to −4 EV
  to survive Standard. Pinning `--base-look linear` and keeping −1 would test the same thing as
  before; −4 under Standard tests something weaker.
- **Not pinned:** snapshot and history round trip of `baseLook`; the Reset-all path at window
  level; the "(superseded)" texts in `info` and the combo, which cannot be tested until a superseded
  look exists. A partial *develop* preset does not exist in the code base yet (only export presets),
  so that §6 bullet is N/A today. Note it for when develop presets arrive.

### L6 (low, over-engineering)

- `ResolvedBaseLook::known` is read only by tests.
- The last `return {entries.front()…}` in `resolveBaseLook` is unreachable, because
  `defaultBaseLook()` is always in the catalogue.
- `findBaseLook` and `resolveBaseLook` overlap; the codec could use `resolveBaseLook(…).known`.

All are small; I suggest dropping `known` or using it in the codec instead of `findBaseLook`.

### L7 (low, stale text)

- `tests/test_SettingPresentation.cpp`: `notShownYet` still lists `baseLook` ("no panel shows
  yet"), but stage 4 built the combo. Move it to its own "shown by the Base Look combo" list.
- `tests/test_BaseLooks.cpp:31`: "Nothing here renders a pixel: the plan does not read the setting
  yet."
- `tests/test_BaseLookRender.cpp:35`: refers to `tests/gpu/test_GpuBaseLook.cpp`, which does not
  exist; the tests are in `test_GpuPointwise.cpp`.
- `docs/todo.md` step 4: "the panel and the curve overlay remain" (both are done).
- `src/gpu/GpuPlan.h:182`: "The four curves' tables travel in a texture".
- The `develop.frag` header note on `pow` domains does not mention that the Contrast power now
  takes `L(toPerceptual(·))`. It is still ≥ 0, because `L(0) = 0` and `table[0]` is returned for
  x ≤ 0, but the note should say so.
- `_arraw.pyi`: `base_look: str | None = None` where the default is `'linear'` (cosmetic). The
  Python `BaseLookInfo.__repr__` omits `offered`.

### L8 (low, open from the ADR): E4 not measured

Every default RAW render now pays one crossing, one table read and `std::pow(x, 1.0F)` per pixel on
the CPU. ADR §3 asks for a measurement and offers skipping the `pow` at slope 1. A debug build is no
basis for timing, so I did not measure it either. Suggestion: time a release build at 24 MP, Linear
against Standard, before or right after the commit.

### Info: the overlay's coordinates

The dashed base curve is drawn on the user curve's axes. The user curve's x-axis (and the
histogram) is the curve-input tap, which is *after* the look, while the base curve maps the
pre-look perceptual value. The overlay therefore shows the look's shape, not a curve to compose
with the user's. This is what the decision asked for; the tooltip could say so if users misread it.

## Code style (CLAUDE.md)

- **Includes.** Groups and quoting are correct. `BaseLooks.cpp` includes its own public header as
  `"BaseLooks.h"` first, then the private `"BaseLookCatalogue.h"`. The private header was renamed
  to avoid shadowing `<BaseLooks.h>`, which is a sensible choice.
- **Doxygen.** `///` throughout, with noun briefs for types and fields and verb briefs for
  functions.
- **Naming.** Nothing from the `Look → CopiedSettings` rename was renamed back.
- **Formatting.** `just format-check` is clean.
- **Complexity.** No new class hierarchy. The value type `BaseLookDefinition` and the resolver are
  as small as the Match-Camera constraint allows.

## Recommendation

Do M1 (and decide M2) before the commit. L1, L2, L4 and L7 are quick and worth doing in the same
commit. L3, L5, L6 and L8 can follow.

## Recheck (2026-12-16)

Rechecked in `/workspace/.claude/worktrees/base-look`, uncommitted, on top of `c7e236a`. For each
item I read the diff and the code it touches, and I ran the probes below. No production code was
changed.

### Suites

- `just build` (`ARRAW_BUILD_PREFIX=container-`) is up to date.
- `arraw-tests`: all pass, 6,241,815 assertions in 2073 test cases.
- `arraw-widget-tests`: 404 of 405 cases pass. The one failure is
  `test_MaskOverlay.cpp:828/829` ("While stroking only the ring and the new dabs repaint").
  - It fails every time here, 5 runs out of 5 when run alone, so it is not a timing flake.
  - It also fails on the HEAD build in `/workspace/build/container-debug` (3 runs out of 3).
  - The branch does not touch `MaskOverlay*` or its test.
  - So it is pre-existing and not caused by this work. The memory note calls it a flake, but in
    this container it is a deterministic failure, and it should be looked at separately.
- `just py-test`: 813 passed, 2 skipped.
- `just format` changed nothing, and `just format-check` is clean.

### Per finding

| # | Verdict | Evidence |
|---|---|---|
| M1 | **Confirmed** | Each of ADRs 010, 011, 013, 019, 033, 044, 049 and 051 has a dated note or amendment that links ADR 060. ADR 033:134 now says "1024x2" (row 1 R is the base table). ADR 051 records version 4 and the `v4/` fixtures. |
| M2 | **Resolved by option (b), but the stated reason is inaccurate** | ADR 060 §7 now carries an amendment that names `baseLookCurve(id)` as the one public exception, for display only. That resolves the conflict. The reason the amendment gives is that "the app does not include `src/core` (the CMake target keeps that boundary)". That is only half true. `arraw-app-core` has `PRIVATE src/core` (CMakeLists.txt:636–637, unchanged since HEAD), and `CurveHistogramRefresh.h` includes `"ProcessingPlan.h"`. Only `arraw-app-ui`, where `DevelopPanel.cpp` lives, lacks it. Option (a) was therefore possible: an app-core helper could hand the widget the curve. The choice of (b) is fine. The amendment's sentence should say "the widget library (`arraw-app-ui`) does not include `src/core`", or drop the claim. |
| L1 | **Confirmed** | `SettingPresentation.cpp` has a `baseLook` row ("Base look"). `HistoryModel` words the step with the look's name. `test_HistoryModel.cpp` pins "Base look: Standard". `notShownYet` no longer lists `baseLook`. |
| L2 | **Confirmed (by reading)** | `ExportCommand.cpp` accepts any id found in `baseLooks()`, offered or not, and refuses only an unknown one. The message and the help list the offered ids. The new CLI test pins `vivid` and `Standard` as usage errors. Acceptance of a superseded id cannot be run yet, because the catalogue has no superseded look (both are `offered=True`). |
| L3 | **Partly confirmed** | `with_(base_look='vivid')` raises `ValueError` for both `DevelopSettings.with_` and `Photo.with_`, and so does the upper-case `'Standard'` (probed against the built extension). The constructor path is still open: `arraw.ToneSettings(base_look='vivid')` is accepted silently, and `DevelopSettings(tone=...)` → `DevelopState(settings=...)` carries the id on. Accepting it there is defensible, since a document may keep a newer id. The finding was specifically about a silent typo, though, so either refuse it in the constructor too or say why not. No Python test pins the `ValueError`. Add one to `tests/python/test_settings.py`. |
| L4 | **Confirmed** | Only the 3-argument `shapeTone(tone, baseCurve, colour)` remains (`TonePlan.h:293`). The five former callers (`test_ToneCurve` ×2, `test_Sample`, `test_ColorAdjustments`, `test_GpuPointwise`) pass `plan.pointwise.baseCurve`. The GLSL `shapeTone(TonePlan, vec3)` is the shader's own function and is not the trap. |
| L5 | **Confirmed** | The frozen v1–v3 test (`test_BaseLookRender.cpp:109`) now checks the `CurveInput` tap of the fixture's tone settings bit for bit against a chain written out by hand with `CurvePlan{}` (no look). It also checks that `toWorking` is Standard's gain-free matrix. This is no longer a tautology. It covers only the tone part of the fixtures, which is acceptable because the look acts only there. The CLI exposure test is back at −1 EV and pinned to `--base-look linear`. `test_Snapshots.cpp` pins a snapshot round trip for both looks. `test_MainWindowNegative.cpp` pins Reset All → `defaultBaseLook()` and that undo restores `linear`. |
| L6 | **Confirmed** | `ResolvedBaseLook::known` drives `reportBaseLookUnknown` in `SettingCodec.cpp:430`. The last fallback in `resolveBaseLook` is now a lookup of `defaultBaseLook()` by id, and an id of an unknown family (`vivid`) reaches it. `findBaseLook` stays, with 16 references, which is acceptable. Nit: `fallback` is computed before the family loop that may not need it. |
| L7 | **Confirmed, one leftover** | The comments in `test_BaseLooks.cpp`, `test_BaseLookRender.cpp`, `GpuPlan.h` (`curvesLuma`) and the `develop.frag` pow note are now accurate. The `.pyi` shows `base_look: str = 'linear'`, which is correct for `ToneSettings`. `BaseLookInfo` repr includes `offered`. One leftover: `docs/todo.md:260` still says "Open: the CPU cost … (ADR 060 E4)", and the E4 numbers are not written down anywhere in the repo (see L8). |
| L8 | **Partly addressed** | E4 was measured on a whole 24 MP CPU export, with Standard costing about +0.85 s wall and +33% CPU over Linear. E4 asks for the CPU Pointwise pass alone, with and without the slope-1 `pow` skip. Neither was measured, and the summary says the machine was loaded. The result is not recorded in ADR 060 or `todo.md`. Record it under E4 as a provisional whole-export figure, and keep a pass-level measurement and the `pow` skip open. |

### Remaining before commit

1. Correct the reason given in the ADR 060 §7 amendment (M2). It is a docs-only change.
2. Add a Python test for `ValueError` on an unknown `base_look`, and decide whether the `ToneSettings`
   constructor should refuse it too (L3).
3. Record the E4 figures in ADR 060 / `todo.md`, and mark what is still open (L7 leftover, L8).
4. Separately: `test_MaskOverlay.cpp:828/829` fails deterministically on HEAD in this container,
   so it is not this branch's flake.

With 1–3 done, the branch is ready to commit. None of them changes rendering.
