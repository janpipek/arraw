# Review: linear DNG and external-tools hook implementation (2026-12-20 step list)

## B0 — ADR 063 and ADR 064: check the resolution, commit the docs (round 1)

Scope: the uncommitted one-line change in `docs/ideas/external-tools-hook-plan.md` (the
cross-file-system move now cites B7c instead of B7a), and the B0 acceptance itself: the five
documents checked against each other, the resolved findings of
`claude-opus-5-5_2026-12-20_linear-dng-plan.md` and the step list.

**Verdict: the edit is correct, but B0's acceptance ("no contradiction between the five documents")
is not met yet.** The diff touches `docs/` only and `just format-check` passes. Both ADRs stay
proposed. The colour, exposure, EXIF, alpha and libtiff resolutions (review findings 1, 2, 3, 5, 7,
8, 10, 11, 16) agree between the ADRs and the two detailed plans. No code changed, so the code-style
and threading checks do not apply.

Findings, most severe first:

1. **Medium: ADR 063 does not carry the repeated-frames resolution (review finding 9) into its
   contracts.** §8 (lines 193-194) says a run never throws *except* for an invalid tool, a mode the
   tool does not accept, or too few frames. §10 (line 209) lists the usage errors without an input
   given twice. The hook plan (B7a, B8) has both as `std::invalid_argument` and exit 2, and ADR 063 §1
   itself says a repeated frame is refused. Fix: add "a frame given twice" to both lists.
2. **Medium: the documents disagree on cancelling with `keepWorkdir`.** Always deleted: ADR 063 §5
   and §8, and the hook plan's "Working folder" row (keeping applies to failure, and to success with
   the option). Kept: the hook plan's run step 9 ("unless the run failed or `keepWorkdir` is set") and
   round-1 resolution 10 ("unless kept"). B7a's cancel test does not say which. Options: (a) always
   delete on cancel, and correct step 9 and item 10 (matches the ADR); (b) keep it when asked, and
   correct the ADR and the row.
3. **Medium: the libtiff text is out of date since 7a527a2, and the gate is already met here.**
   `libtiff-dev`, the Fedora `BuildRequires` and `docs/development.md` are done, and `pkg-config`
   reports libtiff 4.7.0 in this container. Still saying otherwise:
   - linear plan: "What the code does today" (line 71), D0's prerequisite and package bullets
     (254-262), D0's "Files touched" row, the first risk (466) and open question 5;
   - hook plan: open question 5 (841).

   D0 as written would redo finished work, and an open question looks like a blocker. Fix: mark
   question 5 answered, reduce D0 to the CMake side and `TiffSupport`, keep the gate as a check.
4. **Low to medium: the `MovesSidecar` rule is wider than `sidecarPath`, though the plan says it
   follows it "exactly"** (ADR 064 §6, linear plan Decisions, D3 and resolution 4). In
   `Sidecar.cpp:1503`, a JPEG that already shares its stem with a RAW is already named
   `IMG_1234.JPG.xmp`. Adding `IMG_1234.tif` beside `IMG_1234.CR3` + `IMG_1234.JPG` therefore moves
   nothing, yet the rule ("an image of that stem that is not a RAW") numbers the file, or fails it
   under `Refuse`. RAW+JPEG folders are common. Options: (a) define it as "the sidecar name of an
   existing image would change, or the new file would take an existing `<stem>.xmp`"; (b) keep the
   simple rule and drop "exactly". (a) changes the design slightly, so the architect should decide
   before D3; it need not hold up B0.
5. **Low: `external-tools-plan.md` lags behind the step list and the templates.**
   - Line 43 names "B0 to B11, with B7a/B7b, B10b and … B11b". B7c, the step this diff is about, is
     missing.
   - The preset sketches (lines 72-78) lack `align_image_stack -l`, `nona -r hdr` and
     `--blend-colorspace=identity`. Step 4 of the same file has the last two. Add them, or point to
     the hook plan's "Built-in templates".
6. **Low: smaller mismatches.**
   - Linear plan D0 (line 259) says B5 and B6 may run before libtiff is there; the hook plan (340,
     843) says B5, B6 and B7c.
   - The free-space estimate in ADR 063 §5 leaves out the hook plan's extra 2 or 4 bytes per pixel for
     sources with transparency.
   - Round-1 resolution 3 cites only B6 for the free-name rule; B7c implements it.
   - The B0 row of "Files touched" (724) leaves out both plans and the review.
7. **Low: a promised notice has no step.** The hook plan's Risks (749-751) say the run dialog and the
   CLI list frames without lens corrections. B4, B8 and B10 neither implement nor test it. Add it to
   B4 (a warning in `FramePlan`) and B8/B10, or drop the sentence. This is a gap in the plan, not a
   wording fix, so it can wait until B4.

Suggested for this step: 1, 2 (option a), 3, 5 and 6, all wording. Leave 4 and 7 to the architect,
before D3 and B4.

## B0 — ADR 063 and ADR 064: check the resolution, commit the docs (round 2)

Scope: the uncommitted changes to both ADRs and the three plans, against the round-1 findings.

**Verdict: nearly there. Findings 1 to 3 are contradictions or false statements and should be fixed
before the commit; all are wording.** Round-1 findings 1, 2 (option b: `--keep-workdir` also keeps
the folder on cancel), 5 and 6 are fixed consistently. Finding 3 is fixed except for item 2 below.
Findings 4 and 7 are deferred, with notes at D3 and B4. The diff touches `docs/` only,
`just format-check` passes, and both ADRs stay proposed. There is no code to check for style,
threading or tests.

Findings, most severe first:

1. **Medium: the blend-space rationale contradicts the installed tools' help, which ADR 063 now
   cites.** ADR 063 §4 (lines 140-143) says identity space is something enblend and enfuse "are
   believed not to use by default for integer images", then adds that the options appear in the
   installed tools' help. The hook plan (after "Built-in templates") says they blend integer images
   in CIECAM02 by default and treat an untagged image as sRGB. The help of both installed 4.2
   programs says the default is CIELUV for images with an ICC profile, and IDENTITY for images
   without one and for all floating-point images. Arraw's linear TIFFs carry no profile, so identity
   is already the documented default for the frames, in 16 bits too. Keep the option (explicit, and
   it guards against a profile added by an intermediate tool), but correct the reason in both
   places. The B11 fallback "float frames only ... the 16-bit fallback is withdrawn" rests on the
   same belief and should be reworded. This is what the help says; blending was not run.
2. **Medium: the hook plan still contradicts itself on the installed tools.** "What the code does
   today" (lines 181-183) says the container image predates the merge tools and that real-tool tests
   skip until `just sandbox-build`. Line 269, changed here, says they are installed, and they are
   (`enblend`, `enfuse`, `nona`, `cpfind`, `align_image_stack`, `pto_gen`). Two more leftovers:
   "Option spelling" in the hook plan ("believed to exist") and linear plan resolution 2 ("Option
   names are unverified here"), against ADR 063's new sentence. The names are in the help; only the
   effect on linear data is unverified.
3. **Low to medium: ADR 064's new claim about macOS is false.** The Consequences now say the headers
   for the container, CI, Fedora, Windows and macOS "are in the dependency lists". 7a527a2 covers
   Debian/Ubuntu, Fedora and vcpkg only; `docs/development.md` has no macOS or Homebrew list. The
   same diff removes D0's "Homebrew `libtiff` (macOS)" bullet, so the gap is no longer tracked.
   Options: (a) say "all but macOS, which has no list yet"; (b) keep a one-line Homebrew note in D0.
4. **Low: the deferred `MovesSidecar` problem is noted only at D3.** ADR 064 §6 still states the
   wider rule as a consequence of `sidecarPath`, and linear plan resolution 4 still says "exactly".
   With `IMG.CR3` and `IMG.JPG` present, the JPEG is already `IMG.JPG.xmp` (`Sidecar.cpp:1503`), so
   a new `IMG.tif` moves nothing. Add a pointer to the D3 note in ADR 064 §6 and drop "exactly". The
   design choice can still wait for D3.
5. **Nit: unwrapped lines from this edit.** ADR 063 lines 142, 149, 187 and 209, hook plan lines 339,
   428 and 430, and linear plan line 380 run to 105-198 characters in files wrapped at about 100.

Note for the runner, not a defect in the diff: the D0 entry in `plan-steps-2.json` still lists the
package files and "Add libtiff-dev, the Fedora spec and the docs". The plan now limits D0 to the
CMake side and `TiffSupport`, so D0's prompt must keep saying that the plan wins.

## B0 — ADR 063 and ADR 064: check the resolution, commit the docs (round 3)

Scope: the uncommitted changes to both ADRs and the three plans, against the round-2 findings and the
installed tools (enblend and enfuse 4.2, run here on synthetic 256 x 256 frames).

**Verdict: the five documents now agree with each other, but one claim they share is wrong for float
frames, the presets' default. Correct the wording of finding 1 before the commit; the design choice
behind it belongs to the architect, before B1.** Round-2 findings 1 to 5 are fixed, apart from the
leftovers in findings 2 and 3 below. The diff touches `docs/` only, `just format-check` passes, and
both ADRs stay proposed. There is no code to check for style, threading or tests.

Findings, most severe first:

1. **Medium: identity blend space does not make float blending linear.** ADR 063 §4 says "The result
   stays linear because blending is pinned to identity space". The hook plan (after "Built-in
   templates", `enfuse` contrast, architect answer 6), linear plan resolution 3 and
   `external-tools-plan.md` step 4 say the same. Measured with `--blend-colorspace=identity` on two
   overlapping flat frames of different colours:
   - 16-bit frames: enblend and enfuse both mix linearly. All three channels have the same mixing
     weight within 0.0001.
   - float frames: both mix in `log(1 + v)`. The weights agree within 0.0001 only after that
     transform, and differ by up to 0.019 on the linear values. Halfway between 0.12 and 0.61 the
     result is 6 % below the linear mix, and the error differs per channel, so there is a slight
     colour shift.

   16-bit frames written with `--depth=r32` behave like float. Equal values are unaffected, and dark
   data nearly so; the error shows where bright, differing values are blended. B11 would miss it: its
   linear-blending test uses 16-bit frames only. The new text is right that identity is the default:
   the option and the default gave the same values in both depths.
   - For B0: limit the claim to 16-bit frames in those places, state the float behaviour, and add a
     float case to B11's blending test.
   - For the architect, before B1 fixes the presets' `linearDepth`: (a) keep float and accept the
     error, with a looser float tolerance; (b) use 16-bit frames, which blend linearly but depend on
     how `nona` treats integer input; (c) keep float, hand the frames over scaled down (for example
     by 1/16, where `log(1 + v)` is nearly linear) and scale the result back on reading.
2. **Low: the linear plan's Decisions row on sidecars still states the wide rule as what `sidecarPath`
   does** ("changes the sidecar name of an image of the same stem ... when that image is not a RAW").
   ADR 064 §6, resolution 4 and the D3 note now say it is wider than needed. Add "see the note under
   D3" to the row.
3. **Nit: leftovers of the edit.**
   - Re-wrapping left short broken lines: ADR 063 §5 ("times" / "4 for a panorama") and §10 ("are a
     usage" / "error"), and the hook plan under "Option spelling" ("B11" / "confirms") and after the
     step table.
   - The hook plan's last section is headed "Open questions" but holds only an answered one. Move
     item 5 to the answered list, or say that none are open.

Notes for the runner, not defects in the diff:
- `plan-steps-2.json` is behind the plans: D0 still lists the package files and "Add libtiff-dev", and
  B11 still says its `[real]` tests "skip here", though the tools are installed. The plans win.
- This review file is untracked; B0's commit must add it.

## B0 — ADR 063 and ADR 064: check the resolution, commit the docs (round 1)

(The fourth B0 pass in this file; the workflow restarted its round numbering.)

Scope: the uncommitted changes to both ADRs and the three plans, against the round-3 findings, the
user's decision on float frames, and the installed tools (Hugin, enblend and enfuse 4.2, run here on
small synthetic frames).

**Verdict: fix findings 1 and 2 before the commit; both are wording in the plans and ADR 063.** The
float decision is recorded consistently and is not questioned here. The diff touches `docs/` only,
`just format-check` passes and both ADRs stay proposed. There is no code to check for style,
threading or lifetime.

Findings, most severe first:

1. **Medium: the 16-bit fallback for the panorama does not work as written.** The hook plan (lines
   281-283) falls back to "16-bit frames (`linearDepth: 16`) with the same settings", so with
   `nona -r hdr`. ADR 063 §4 and template step 6 say that option means "no response curve". That holds
   for float input only. `pto_gen` marks float frames as linear (`Rt1`) but not 16-bit ones. Measured
   with `pto_gen` then `nona -r hdr -m TIFF_m`, mean of the first frame:

   | Frames | Input | Output | Layers |
   |---|---|---|---|
   | float | 0.325 | 0.325 | float |
   | 16-bit | 0.325 | **0.128** (a response curve is applied) | float |
   | 16-bit, `Rt1` added to the project | 0.325 | 0.325 | float |
   | 16-bit, without `-r hdr` | 0.325 | 0.325 | 16-bit |

   With `-r hdr` the layers are float in every case, so `enblend` would also mix them in log(1 + v),
   and the fallback would lose the linear blending it is meant to give. Fix: say the 16-bit fallback
   drops `-r hdr`, and limit "no response curve" to float frames in ADR 063 §4 and step 6. B11's
   "nona remaps linear float frames" test covers float only; add a 16-bit case if the fallback is
   used.
2. **Medium: the new B11 float test cannot show what its name says.** "enblend and enfuse mix two
   float frames in log(1 + v)" only checks that two values 5 % apart have a midpoint within 1 % of the
   linear mean. For 0.5 and 0.525 the log midpoint is 0.01 % from the linear one (0.02 % measured with
   `enblend`), so the test passes for linear blending too, and never covers the documented 6 %.
   Fix: blend well-separated values (0.12 and 0.61, with a different ratio per channel). Check that
   the channels share one mixing weight in log(1 + v), and that the result is about 6 % below the
   linear mean at the middle. Keep the 5 % case as a second check.
3. **Low: the linear plan's Decisions row on sidecars is still unqualified** (round 3, finding 2). It
   gives the wide rule as what `sidecarPath` does, while ADR 064 §6, resolution 4 and the D3 note call
   it wider than needed. Add "see the note under D3".
4. **Low: "B0 review, finding 7" (hook plan, B4) and "B0 review, finding 4" (linear plan, D3) are
   ambiguous.** The hook plan's header uses "the B0 review" for the 2026-12-19 review, whose findings
   4 and 7 are about `cmd /c` and free space. This file also has several rounds. Name the file and
   "round 1" (the first section).
5. **Nit: text left over from the edits.**
   - The hook plan's "Open questions" section holds only an answered question (round 3, finding 3).
   - Lines broken short: ADR 063 §5 ("times") and §10 ("are a usage" / "error"); the hook plan under
     "Option spelling" ("B11") and after the step table. One line of about 170 characters under
     "`enfuse` contrast on linear data".
   - "Still unverified are `nona -r hdr`, ..." (ADR 063 §4) can be narrowed: in this container it keeps
     float values and float layers (table above). B11 still has to confirm it on CI.

Notes for the runner, not defects in the diff:
- The D0 and B11 entries of `plan-steps-2.json` are still behind the plans; the plans win.
- B0's commit must add this untracked review file.

## B0 — ADR 063 and ADR 064: check the resolution, commit the docs (round 2)

(The fifth B0 pass in this file.)

Scope: the uncommitted changes to both ADRs and the three plans, against the previous pass's
findings, and the installed tools (Hugin 2025.0.1, enblend and enfuse 4.2, run here on synthetic
frames).

**Verdict: ready to commit. Nothing blocks B0; finding 1 is a test recipe best corrected now, or in
B11 at the latest.** All five findings of the previous pass are fixed apart from the wrapping nit.
The five documents agree on step ids, order, frame modes, the float decision and cancelling. The
MovesSidecar rule and the lens-correction notice are deferred, with notes at D3 and B4. The diff
touches `docs/` only, `just format-check` passes and both ADRs stay proposed. There is no code to
check for style, threading or lifetime.

Measured again here, and as the documents say: `nona -r hdr` keeps float values (mean 0.331 to
0.331) and darkens 16-bit frames (0.331 to 0.136, float layers); without the option 16-bit frames
keep their values and depth; only float frames get `Rt1`; `enblend` mixes float frames in log(1 + v)
(0.343 at half weight for 0.12 and 0.61) and 16-bit frames linearly.

Findings, most severe first:

1. **Low to medium: B11's blending tests do not work for `enfuse` as described** (hook plan, B11,
   "enblend and enfuse mix two float frames in log(1 + v)", and the 16-bit test under "Linear
   blending"). The text leaves the weights open. Measured on two fully overlapping flat frames,
   0.12/0.30/0.05 and 0.61/0.45/0.50:

   | `enfuse` weights | Float: log(1 + v) weight per channel | 16-bit: linear weight per channel |
   |---|---|---|
   | default (exposure) | 0.2945, 0.2945, 0.2945 | 0.7345, 0.7345, 0.7345 |
   | the preset's (contrast only) | 0.486, 0.453, 0.487 | 0.497, 0.490, 0.498 |

   - With the preset's weights the channels do not share one weight within 0.001, in either depth.
     The likely cause is that flat frames have no contrast, so every weight is zero.
   - With the default weights they do, but the weight is not one half, so the "6 % below the linear
     mean" check applies to `enblend` only.
   - `enblend` places its seam itself: half weight fell at x = 73, 127 or 189 in an overlap of 64 to
     191. "Its midpoint is `(a + b)/2`" must mean the pixel of half weight, not the middle of the
     overlap.

   Fix: use exposure weights for `enfuse` in both tests, judge both programs by the shared channel
   weight (linear in 16 bits, log(1 + v) in float), and keep the 6 % check for `enblend`.
2. **Low: no step adds libtiff to README's build requirements.** `README.md` (Building, from line
   16) names the packages for LibRaw, exiv2 and lensfun. Once D0 makes `find_package(TIFF 4.5
   REQUIRED)` mandatory, a build that follows the README alone fails. D0's files leave README out and
   L7 touches it for formats only. Fix: add `README.md` to D0.
3. **Nit: text left over from the edits.**
   - Linear plan: the Decisions intro says "the open questions at the end ask about the ones that
     change behaviour", and the last section is still headed "Open questions", though all are
     answered.
   - Hook plan: "answered by the architect" heads a list whose items 5 and 6 were settled by commit
     7a527a2 and by the user. "The user may overrule any of these" reads oddly for item 6.
   - Unwrapped lines of more than 105 characters: ADR 063 §5 ("tool, and the destination folder");
     hook plan, the Decisions intro, the 16-bit fallback, "`enfuse` contrast" and the B4 note; linear
     plan, the D3 note and resolution 2.

Notes for the runner, not defects in the diff:
- The D0 and B11 entries of `plan-steps-2.json` are still behind the plans; the plans win.
- B0's commit must add this untracked review file.

## B1 — Tools, templates, modes and built-in presets (pure) (round 1)

Scope: `include/ExternalTools.h`, `src/core/ExternalTools.cpp`, `tests/test_ExternalTools.cpp` and the
two `CMakeLists.txt` entries, against the hook plan ("Templates", "Built-in templates", B1) and ADR 063
§4 and §8. Findings 1 and 2 were reproduced with a small program linked to `ExternalTools.cpp`. The
test suites were not run again.

**Verdict: sound and close to the plan; fix finding 1, and preferably 2 and 3, before the commit.** The
built-in argument vectors match the plan word for word. The step only adds code, so no existing
behaviour changes, and there is no shared mutable state (the built-ins are a `const` function-local
static).

Findings, most severe first:

1. **Low to medium: `findPrograms` looks up the raw program text, `expandStep` runs the unescaped
   one** (`ExternalTools.cpp`, `findPrograms`, `step.argv.front()`). A program written `{{sh}}` passes
   `validateTool` and expands to `{sh}`, but `findPrograms` searches for `{{sh}}`. A program with a
   brace in its name or path is therefore always reported missing, and B5 cannot match
   `ProgramLocation::program` to the expanded `argv[0]`. Fix: unescape the program through
   `parseArgument` in `findPrograms`, decide what it does for an invalid one (report it not found, as
   it must not throw for a tool the dialog is still editing), and add a test.
2. **Low: `validateTool` accepts the result extension `xmp`.** The result would be placed as
   `<stem><suffix>.xmp`, which is a sidecar's name: arraw would treat the tool's output as develop
   settings, and B6 would then refuse to write the real sidecar. The plan asks for unsafe extensions
   to be invalid. Fix: refuse `xmp` in any case, with a test. Option: accept only extensions arraw can
   open, which also catches `txt` or `exe`, but ties this file to the format list.
3. **Low: the preset tests would miss most template mistakes.** "The built-in presets ask for linear
   blending and HDR remapping" looks for four strings anywhere in the tool. Dropping
   `--exposure-weight=0`, `--saturation-weight=0`, `--contrast-weight=1`, `--hard-mask` or `-m`, or
   separating `-r` from `hdr`, passes. Without the zero weights `enfuse` would fuse by exposure, and
   nothing would fail before B11. Fix: compare the expanded steps of both presets with the plan's full
   argument vectors.
4. **Low: the rule that the program must be plain text is in neither the header nor the plan, and is
   only half tested.** `validateTool` refuses `{workdir}/merge.sh` as a program. That is reasonable,
   since `findPrograms` has no values to expand, but the grammar lets a scalar placeholder sit inside
   an argument, so a user may expect it to work. Fix: state it at `ToolStep::argv`, and test a scalar
   placeholder as the program (only `{inputs}` is tested).
5. **Nit: messages and small style points.**
   - The extension message says "letters and digits", but `_` and non-ASCII bytes are accepted too;
     the suffix message leaves out non-ASCII. Bytes that are not valid UTF-8 also pass.
   - `{inputs}` as the program gives one problem; `x{inputs}` gives two for the same argument.
   - `ExternalTools.cpp` uses `std::pair`, `std::move`, `std::size_t` and `QByteArray` without
     including `<utility>`, `<cstddef>` and `<QByteArray>`.
   - The brief of the `FileLister` type ("Lists the files...") is in verb form; CLAUDE.md asks for a
     noun form on types ("Function that lists...").
   - The `default: break;` in `expandStep`'s switch silences the compiler's warning if a new
     placeholder kind is added. Name `Inputs` and `Files` instead.
   - The `findPrograms` test is compiled out on Windows, where `PATHEXT` makes the lookup differ. A
     Windows case with a `.bat` file would cover it; otherwise say in a comment why it is left out.

No over-engineering found. Nothing here needs an architect's decision.

## B1 — Tools, templates, modes and built-in presets (pure) (round 2)

Scope: the same files after the round 1 fixes, against the hook plan ("Templates", "Built-in
templates", B1) and ADR 063 §4 and §8. Findings 1 and 2 and the relative-path nit were reproduced
with a small program linked to `ExternalTools.cpp`. The test suites were not run again, and
`clang-format` is not on this shell's `PATH`, so formatting was not checked.

**Verdict: ready to commit.** Nothing found blocks it. Findings 1 and 2 are small and could also be
closed in B2 or B3b, where names and arguments first arrive from a file.

Round 1: findings 1 to 4 are fixed and tested (unescaped program lookup, `xmp` refused in any case,
both presets compared with the plan's full argument vectors, the plain-text program rule documented
and tested). The nits are fixed too, except that a program such as `x{inputs}` still gives two
problems for one argument, and non-UTF-8 bytes still pass.

Findings, most severe first:

1. **Low: `validateTool` accepts a name that can never be looked up** (`ExternalTools.cpp`, the
   `tool.name.empty()` check). A name of white space or with control characters, such as `" \n"`, is
   valid here. B2 compares names with `presetNamesEqual`, for which an invalid name equals nothing,
   so such a tool would be listed as usable but never found by `tool run` or replaced by a save.
   Fix: require `normalizedPresetName(tool.name)` to give a value, with a test for a blank name and
   one with a control character. Option: leave it to B2 and B3b, and say so at `validateTool`.
2. **Low: a NUL character in an argument is accepted.** JSON can carry one as `\u0000`. No program
   can receive it, and `findPrograms` cuts the name there (`name.c_str()`): the program `sh\0zzz` is
   valid and is reported found as `/usr/bin/sh`, while `expandStep` returns the full text. Fix:
   refuse NUL in `validateTool` for every argument, with a test.
3. **Nit: small points.**
   - A program with a relative path, such as `./merge.sh`, is valid but is only looked for below the
     search paths and `PATH`, never in the working folder or the current one. State at
     `ToolStep::argv` that a program is a bare name or an absolute path.
   - `kModeTokens` uses a `k` prefix; the other constants in `src/core` do not (`knownKeys`,
     `stageTable`, `decodingTable`).
   - `tokenOf` returns "apply-settings" for a value outside the enum, which would hide a missing
     table row if a mode is added. The round trip test lists the four modes by hand, so it would not
     notice either.
   - `ExternalTool` has no `operator==`, unlike `ExportPreset`. B2's "written and read back is the
     same" will want one; it can be added there.

No behaviour change outside the new files, no threading or lifetime issue (the built-ins are a
`const` function-local static), and no over-engineering found. Nothing needs an architect's decision.

## B2 — external-tools.json (round 1)

Scope: `src/core/ExternalToolsJson.{h,cpp}`, the two notices (`Diagnostics`, `DebugLog`,
`StreamDiagnostics`), the v1 fixtures and `tests/test_ExternalToolsJson.cpp`, against the hook plan
(B2, "Templates"), ADR 063 and, for the pattern it mirrors, ADR 054. Findings 1 and 2 were reproduced
with a small program built from these sources. The test suites were not run again.

**Verdict: follows the plan; fix finding 1 before the commit, preferably 2 and 3 too.** The format,
frozen defaults, size limit, newer-file handling and verbatim unusable tools match the plan.

Findings, most severe first:

1. **Medium: a malformed `searchPaths` or `workRoot` is lost on the next write**
   (`ExternalToolsJson.cpp`, `readSearchPaths` and the `workRoot` branch of `readExternalTools`).
   Such a value is reported, then stored nowhere, so `writeExternalTools` leaves it out. Reading
   `"workRoot": ["/big"]` and `"searchPaths": {"windows": "C:\\Hugin", "linux": ["/a", {"path": "/b"}]}`
   and writing it back gives only `"linux": ["/a"]`. Once B3b's store writes through this, saving any
   unrelated tool deletes a user's typing mistake (a string instead of a list is an easy one) or a
   form a newer arraw added without raising the version. Unknown keys and unusable tools are
   protected from exactly that. Fix: keep the raw `searchPaths` and `workRoot` values and write them
   back unless the decoded value was changed. Nothing in the plan edits them, so writing the raw
   values back may be enough. Extend "Malformed search paths and work root are reported and dropped"
   with a write.
2. **Low: the name and NUL rules are outside `validateTool`** (`readSteps`, `toolEntry`). This is
   B1 round 2's findings 1 and 2, closed here only for the file. The NUL check is written twice, and
   `validateTool` still reports no problem for a tool named `"\a"` with a NUL in an argument. B10b's
   dialog takes its messages from `validateTool`, so it would call the tool valid and then get an
   exception on save. The header's definition of "usable" does not mention the NUL rule either.
   Fix: move both checks to `validateTool`, with tests, and drop the two copies.
3. **Low: `folded()` is a copy of `foldedPresetName`**, which `ExportPresetsJson.h` already offers to
   `src/core`. The plan asks for the presets' folding; with two copies the rules can drift, and the
   B3b store needs the function as well. Fix: include `"ExportPresetsJson.h"` and call it. `qs`,
   `utf8`, `isBlank` and the entry ordering are copied too; a small private JSON helper header could
   hold the first three, but that is optional.
4. **Low: the frozen version 1 defaults are taken from the struct.** `EntryReader::read` starts from
   `ExternalTool{}`, so absent `kind`, `modes`, `resultExtension` and `linearDepth` follow
   `include/ExternalTools.h`. Changing a default there changes how existing files read. The tests
   would catch it, but the code says "frozen" only for `defaultMode`. Fix: set the version 1 values
   explicitly at the top of `read()`.
5. **Low: test gaps.**
   - The JSON log names `external_tool_unusable` and `external_tools_unreadable` are not tested;
     the preset ones are (`test_Cli.cpp`, "The export preset notices have stable names in the JSON
     log"). Add two rows there.
   - The write order of unusable and nameless entries ("nameless ones last") is documented but not
     checked; "An unusable tool is kept verbatim" only looks for each entry somewhere in the list.
   - The round trip does not compare `apple`'s fields or the first step of `zebra`. An `operator==`
     on `ExternalTool` (B1 round 2, finding 3) would make it one comparison.
6. **Nit: small points.**
   - One bad folder in a list gives "'searchPaths.linux' cannot be read, so it was ignored", though
     the other folders are used, and the same sentence is repeated for every bad folder. Name the
     position, such as `searchPaths.linux[1]`.
   - `kPlatforms` has a `k` prefix, unlike the other constants in this file.
   - `ExternalToolsJson.h` uses `std::size_t` without `<cstddef>`; the `.cpp` uses `std::pair` and
     `std::move` without `<utility>`; the test uses `std::invalid_argument`, `std::vector` and
     `std::pair` without `<stdexcept>`, `<vector>` and `<utility>`.
   - `ExportPresetFileState` is reused for the tools file, but its brief says "What reading the
     presets file found". Widen the brief, or rename the type when B3b makes it part of a second
     public API.

No behaviour change outside the new files apart from the two added notices, and no threading or
lifetime issue: the functions are pure, and the one static is a `const` set. Apart from the copies in
finding 3, no over-engineering. Nothing needs an architect's decision.

## B2 — external-tools.json (round 2)

Scope: the same files after the round 1 fixes, plus the new rules in `validateTool`, against the hook
plan (B2) and ADR 063. Finding 1 and the UTF-8 nit were reproduced with a small program built from
these sources. The `[tools]` cases of the existing `container-debug` build and `just format-check`
pass; nothing was rebuilt and the full suites were not run.

**Verdict: fix finding 1 before the commit; it is a small change.** All round 1 findings are fixed and
tested, apart from the optional shared helpers (`qs`, `utf8`, `isBlank`).

Findings, most severe first:

1. **Medium: writing the file can change which of two tools with the same folded name is used**
   (`ExternalToolsJson.cpp`, `entryBefore`). The reader uses the first entry and calls later ones
   duplicates. The writer breaks ties between equal folded names by the name as written, so capitals
   go first. Measured with `Stitch` (suffix `-first`) followed by `STITCH` (suffix `-second`):

   | | Used | Duplicate |
   |---|---|---|
   | Read | `Stitch`, `-first` | `STITCH` |
   | Written and read again | `STITCH`, `-second` | `Stitch` |

   If the first entry is unusable for another reason (an unknown kind), the write makes the second
   one usable. Once B3b saves through this, saving any unrelated tool can change the commands that
   run under a name. Fix: return `fa < fb` only; the sort is already stable, so file order is
   kept among equals (nameless entries then also keep file order). Add a write and a second read to
   "Names that fold alike: the first is used".

   `ExportPresetsJson.cpp` has the same `entryBefore` and the same fault: `Web` (quality 10) followed by
   `WEB` (quality 90) gives quality 10 before a write and 90 after. That bug predates this step.
   Options: (a) fix both here, with a preset test; (b) fix the tools file here and the presets in
   a commit of their own, which keeps this step free of preset behaviour changes.
2. **Nit: text that is not valid UTF-8 is accepted from code.** `toolEntry` takes an argument holding
   the byte `0xFF`; `raw` then holds U+FFFD while `tool` keeps the byte, so the tool differs after a
   read. A file read by arraw cannot cause it. Refuse it in `validateTool`, or leave it.

The format, frozen defaults, size limit, newer-file handling and verbatim unusable tools match the
plan. The only change to existing behaviour is the stricter `validateTool` (names and NUL), which
round 1 asked for. The functions are pure, so there is no threading or lifetime issue. No
CLAUDE.md style violations or over-engineering found, and nothing needs an architect's decision.

## B2 — external-tools.json (round 3)

Scope: the same files after the round 2 fixes, against the hook plan (B2) and ADR 063. Findings 1
and 2 were reproduced with small programs built from these sources. The `[tools]` cases of the
existing `container-debug` build (32 cases) and `just format-check` pass; nothing was rebuilt and the
full suites were not run.

**Verdict: ready to commit.** Round 2's finding 1 is fixed: `entryBefore` compares folded names only,
and the two "Names that fold alike" cases write and read again. The same fault in the export presets
is left to a commit of its own, noted in the plan under B3a. No finding below blocks the commit.

Findings, most severe first:

1. **Low: a relative `workRoot` or search path is accepted without a notice**
   (`ExternalToolsJson.cpp`, `readSearchPaths` and the `workRoot` branch). `"workRoot": "rel/dir"` and
   `"linux": ["bin", "~/x"]` are read as valid. `findPrograms` then resolves `bin` against the
   directory arraw was started in: the same tool was found when started from one directory and not
   from another, and a program in the current directory can be picked before the one on `PATH`. `~`
   is not expanded. Neither the plan nor the ADR says what a relative folder means. Nothing uses
   these values yet, so this can wait for B3b, but it should be settled before a run uses them.
   Options: (a) treat a path that is not absolute as malformed, reported and kept as read, checking
   only this platform's list, since `C:\...` is not absolute on Linux; (b) resolve it against the
   configuration directory. (a) is simpler and fits the code that is there.
2. **Nit: a lone surrogate escape in the file is dropped without a notice.** An argument written as
   `"\ud800"` is read as an empty argument in a usable tool, and written back as `""`; the name
   `"A\ud800"` becomes `A`. This corrects round 2's finding 2, which said that a file cannot cause
   such a change. Only a hand-made file would hold one, so leaving it is reasonable.
3. **Nit: the order of includes in `ExternalTools.cpp`.** The new `<ExportPresets.h>` sorts ahead of
   the file's own header. CLAUDE.md wants the own header first, in quotes: `"ExternalTools.h"`,
   a blank line, then `<ExportPresets.h>`.
4. **Nit: two small test gaps.** No case reads `"modes": []` (it is unusable, "The tool accepts no
   mode.", as it should be), and `objectOf` in `test_ExternalToolsJson.cpp` is the only helper
   there without a Doxygen brief.

The format, frozen defaults, size limit, newer-file handling and verbatim unusable tools match the
plan. The only change to existing behaviour is still the stricter `validateTool`, which round 1 asked
for. The functions are pure, so there is no threading or lifetime issue, and no over-engineering was
found. Finding 1 needs a decision by B3b, not an architect.

## B3a — The config file lock, extracted (round 1)

Scope: `src/core/ConfigFileLock.{h,cpp}` (new), `src/core/ExportPresetStore.cpp` and `CMakeLists.txt`,
against the hook plan (B3a) and ADR 054 section 5. The old and new code paths were compared line by
line. The existing `container-debug` build is up to date with these sources; its `[presets]` cases
and `just format-check` pass, and no test file changed.

**Verdict: ready to commit.** No correctness, lifetime or threading fault was found, and no change in
behaviour. The order is the same (create the directory, lock for 2 s, re-read, refuse, apply,
replace), every failure maps to the same `ExportPresetProblem` with the same message, and errors
thrown while applying a change still pass through unchanged. The lock is held until the file has
been replaced, as before.

Findings, most severe first:

1. **Nit: `ExportPresetStore.cpp` no longer includes `<QString>` but still uses `QStringLiteral`** (in
   `setAside`). It compiles only because `<QDateTime>` brings it in. Keep the include.
2. **Nit: `ConfigFileLock.h` is missing from the source list in `CMakeLists.txt`.** The neighbouring
   private headers (`ExternalToolsJson.h`, `ExportPresetsJson.h`, `PathKeys.h`) are listed, and IDEs
   use the list. The build is not affected.
3. **Nit, predates this step: `setAside` with the lock held has no test.** The step rewrote that
   branch, and the existing lock case covers `save` only. The code reads correctly. The step asks
   for unchanged tests, so add the case with B3b, whose store needs the same one.

The two callbacks and `ConfigFileCheck` are the "re-read through a callback" the plan asks for, and B3b
will be their second user, so this is not over-engineering. The size (176 new lines) fits the plan.
The `entryBefore` fault in `ExportPresetsJson.cpp` was rightly left alone; the plan gives it its own
commit. Nothing needs an architect's decision.

## B3b — The external tool store (round 1)

Scope: `src/core/ExternalToolStore.cpp` and `tests/test_ExternalToolStore.cpp` (new),
`include/ExternalTools.h`, the two `CMakeLists.txt`, against the hook plan (B3b), ADR 063 and
ADR 054, whose store this one mirrors. Compared with `ExportPresetStore.cpp` function by function.
Findings 1, 2, 4 and the `~` case of 3 were reproduced, with a small program linked to the existing
`container-debug` library or by compiling the file. The suites were not run again, and the format
was not checked (`clang-format` is not installed here).

**Verdict: fix finding 1, with a test, before the commit.** Findings 2 and 3 are cheap to fix at the
same time.

Findings, most severe first:

1. **Medium: `read` gives the file's tools in file order, not by folded name**
   (`ExternalToolStore.cpp`, `read`). `ExternalToolCatalog::tools` promises "the file's … by folded
   name", as ADR 054 section 4 has it for presets. The preset store sorts in
   `ParsedPresets::catalog()`; this one copies `parsed.entries` as they are. A hand-written file with
   `zeta` then `Alpha` listed `zeta, Alpha`, and `Alpha, zeta` after `zeta` was saved again unchanged.
   `tool list` and the Merge menu would change order after an unrelated save. The same holds for
   `unusable`. The test "The file lists tools by folded name…" misses it, because it checks the order
   only after a save, which sorts the file. Fix: stable-sort the entries in `read` with the writer's
   `entryBefore` (now private to `ExternalToolsJson.cpp`; share it, or add a `catalog()`-like
   function there), and check the order of a hand-written file before any write.
2. **Low: `std::filesystem::u8path` is deprecated in C++20 and adds a compiler warning**
   (`resolved`). It is the only use in `src`, `include` and `tests`. Build the path from a
   `std::u8string`, as `findPrograms` does.
3. **Low: a relative `workRoot` or search path is now taken from the configuration directory, but
   only the header says so.** This settles B2 round 3's finding 1 with its option (b), and is a
   reasonable choice. Two ends are loose: the plan and ADR 063 do not state the rule, and `~/bin`
   silently becomes `<config>/~/bin`, a likely thing to write in a hand-made file. State the rule in
   the plan's Storage row, and either report a leading `~` or say that it is not expanded.
4. **Low: removing a tool can bring back a duplicate.** With `Alpha` and a later `ALPHA` in the file,
   `remove("alpha")` deletes the first, and the second, until then unusable ("duplicate name"),
   becomes the usable tool. The name still runs, with other steps. The preset store does the same, so
   this is no deviation, but for a tool that runs programs it deserves a sentence in the Doxygen of
   `remove`, or removal of every entry that folds alike.
5. **Low: no test for a held lock or a failed write.** `Busy` and `WriteFailed` are mapped in
   `problemOf` and again in `setAside`, and no case reaches them. B3a's finding 3 asked for the
   `setAside` case here. Add "A held lock makes a write Busy" for `save` and `setAside` (a `QLockFile`
   held by the test, as in `test_ExportPresetStore.cpp`), and the unwritable-directory case.
6. **Nit: headers used but not included.** `ExternalToolStore.cpp` uses `std::move` without
   `<utility>` and `QStringLiteral` without `<QString>`; the test uses `std::toupper` without
   `<cctype>` and `std::exception` without `<exception>`.
7. **Nit: `ExternalToolError` says that `what()` names the file**, but the InvalidTool and BuiltIn
   messages do not. The text is copied from `ExportPresetError`, where it is as inexact. "Names the
   file when the file is the cause" would be true.

Otherwise the step matches the plan. Built-ins cannot be saved over or removed, whatever the case; a
shadowed tool is listed and can be removed; a newer or unreadable file is not written; every change
re-reads under the lock; unknown keys, other platforms' paths and unusable tools survive a write. The
store holds only a path, so there is no lifetime or threading issue, and existing behaviour is
unchanged. The near-copy of `ExportPresetStore` (`readFile`, `change`, `setAside`) is acceptable for
two stores; a third should share it. Nothing needs an architect's decision.

## B3b — The external tool store (round 2)

Scope: the same files as round 1, plus the moved `entryBefore` (`ExternalToolsJson.{h,cpp}`) and the
plan's Storage row. Checked against the hook plan (B3b, Storage), ADR 063 and the preset store
(`ExportPresetStore.cpp`) it mirrors. The suites were not run again (they pass, as stated); the
format was not checked.

**Verdict: ready to commit.** Every round 1 finding is fixed:
1. `read` stable-sorts with the shared `entryBefore`; the new case reads a hand-written
   `zeta, Yodel, Alpha, beta` file before any write and checks tools and unusable entries.
2. `u8path` is gone (`std::u8string` built from the string, as `findPrograms` does).
3. The relative-folder rule, and that `~` and environment variables are not expanded, are now in
   the plan's Storage row and the header.
4. `remove` documents that a later duplicate becomes the one used.
5. Held-lock cases for `save` and `setAside`, and an unwritable-directory case, were added.
6. The missing includes were added. 7. The `ExternalToolError` wording is now accurate.

No correctness, lifetime or threading fault was found. The store holds only a path, `read` and
`load` are const and take no lock, and errors thrown inside `apply` (BuiltIn, NotFound, Unusable)
leave the lock by RAII. `shadowed` mirrors `ExportPreset::shadowed` (same brief, same place) and is
neither written to the file nor kept by `save`.

Findings, most severe first (all nits):

1. **Nit: on Windows a root-relative (`\bin`) or drive-relative (`D:bin`) folder is not
   `is_absolute()`**, so `resolved` gives `directory / path`. That yields `<drive of config>\bin` or
   `D:bin` (drive-relative to the process's current folder on D:), not "relative to the
   configuration directory" as the header says. Either treat `has_root_name() || has_root_directory()`
   as "not relative" and say so, or report such folders. Windows is the secondary platform, so this
   can wait for the Windows pass, but the header should not promise more than it does.
2. **Nit: the duplicate behaviour of `remove`, now documented, has no test.** A two-line case
   (`Alpha` and a later `ALPHA`; `remove("alpha")` leaves `ALPHA` usable) would pin the documented
   behaviour, so that a later change to "remove every entry that folds alike" is a conscious one.
3. **Nit: the unwritable-directory test restores the permissions only on the expected path.** If
   `save` threw anything but `ExternalToolError` (for example a `std::filesystem_error`), the
   directory would stay read-only and `TempDir` could not delete it. Restore the permissions in a
   small scope guard, or catch everything in that one call.
4. **Nit, mirrors the preset store: a refused `remove` creates the configuration directory.**
   `changeConfigFile` creates the directory and lock before `apply` throws NotFound or BuiltIn, so
   `arraw tool remove x` with no configuration yet leaves an empty directory behind. Not a deviation
   from ADR 054 and nothing promises otherwise; mention it only if the CLI step cares.

The size (about 280 lines of store, 360 of tests, 130 of header) fits the plan's "about 350 lines"
for the production part. The near-copy of `ExportPresetStore` remains acceptable for two stores.
Nothing needs an architect's decision.

## B4 — Frame modes: capture exposure, preflight and frame recipes (round 1)

Scope: `include/ExternalToolRun.h`, `src/core/ExternalToolRun.cpp`, `tests/test_ExternalToolRun.cpp`
(new) and the two `CMakeLists.txt`, against the hook plan (Frame modes, Linear frames, B4, the
answered questions and review resolutions), ADR 063/064 and plan-steps-2.json (B4). Finding 1 was
reproduced with a small program that uses the same arithmetic. The suites were not run again (they
pass, as stated); the format was not checked.

**Verdict: fix finding 1, with a test, before the commit; settle finding 2.** The rest is small.

Findings, most severe first:

1. **High: the result's Exposure warns "beyond the range" for almost every non-zero headroom**
   (`ExternalToolRun.cpp`, `planLinear`, end). The check is
   `static_cast<double>(plan.resultExposure) != wanted`, where `resultExposure` is a `float`. Any
   `wanted` that is not exactly representable as a float compares unequal although nothing was
   clamped. Reproduced: reference at 1/60 s, darkest at 1/100 s (h = 0.737) gives "the result's
   Exposure would be +0.74 EV, beyond the range; it is set to +1 EV" (the `{:+.0f}` also rounds the
   value shown); f/5.6 against f/8 at half the ISO gives "+0.03 … set to +0 EV". Every bracketed
   series whose steps are not exact powers of two (1/3-stop shutter speeds, any aperture change)
   gets a false warning, which the CLI and dialog will print. The tests miss it because every case
   with a non-zero headroom uses exact doublings (1/100 against 1/50), and the "mixed" case has
   the reference at the darkest frame. Fix: warn when `wanted < darkestExposure || wanted >
   brightestExposure` (in double), and print the clamped value with `{:+.2f}` or as the limit. Add a
   case with h irrational (1/60 against 1/100 at the brighter reference) that checks
   `warnings.empty()` and `resultExposure == Approx(h)`.
2. **Medium: the precondition "to settle by the architect before B4" is still open.** The plan's B4
   opens with: the notice for frames without lens corrections (Risks; this review's first section,
   finding 7) has no step or test. The change neither implements it nor records a decision that
   places it elsewhere. `FramePlan::warnings` is the natural carrier (one line per frame whose
   negative has no vignetting/distortion correction, in linear and probably the rendered modes), so
   B8 and B10 would list it for free. Either add it here with a test ("A frame without lens
   corrections gives a notice, not a problem"), or have the architect write in the plan which step
   owns it.
3. **Low: As Shot resolves to the applied balance, not to `asShotTemperature` as the plan says, and
   the reference may no longer render as it did.** `referenceLight` takes
   `temperatureForGains(camera, appliedMultipliers)`, which matches `whiteBalanceDelta` and is the
   right choice (the plan's "an As Shot reference giving its own `asShotTemperature`" is wrong for
   a file without a neutral); update the plan's "White balance" paragraph to say so. Two loose ends:
   (a) the test "As Shot becomes its temperature" compares with `asShotTemperature` on a fixture
   where both are equal, so it pins neither reading; compare with the applied one, as the tint-only
   section already does. (b) An As Shot reference becomes Custom through
   `temperatureForGains` → clamp to 2000–12000 K and ±150 tint → `whiteBalanceGains`; where that
   round trip is not exact (a neutral off the modelled range, e.g. strong tungsten or LED light) the
   reference frame itself, and so the merge, shifts colour against the reference as the user sees
   it. Consider carrying the reference's camera-channel gains (one camera, so valid for every
   frame) instead of a temperature, or at least add a test that `whiteBalanceDelta` of the
   reference's own `toolFrame` is unity within a tolerance.
4. **Low: missing tests for what the step promises.**
   - `openFrame(Linear, …)` reads the EXIF and, with a document, uses the document: neither is
     tested (only the sidecar flag is). A fixture with capture EXIF, or a check that
     `exif == readExif(path)`, would do.
   - An unreadable sidecar in linear mode: the test checks the flag but not that
     `planFrames(Linear, …)` reports `SidecarUnreadable`.
   - Ignore settings on a JPEG/PNG/TIFF gives the identity (header and plan say so); untested.
   - `toolFrame` keeps the frame's lens settings only via `negative() == negative`; since
     `frame.with(resetState(…))` keeps the whole negative anyway, the `CopySection::Demosaic`/`Lens`
     copy is not what makes the test pass. Fine today (the negative holds only demosaic and lens),
     but a comment, or dropping the two sections from `ownSections`, would say what is really relied
     on.
5. **Nit: include order.** CLAUDE.md puts the file's own header in its own first group;
   `ExternalToolRun.cpp` sorts `<ExternalToolRun.h>` among the other public headers. Other core
   files do the same, so this is consistent with the code base, but not with the rule as written.
6. **Nit: `captureFields` (anonymous namespace) has no `///` brief**, unlike its neighbours.

Otherwise the step matches the plans: brightness is `log2(t·S/N²)` with non-positive or undefined
fields treated as missing; a field no frame records is left out with the agreed warning text, one
missing from some frames fails naming them; the darkest frame sets the common level, the headroom
and the darkest triple (`commonExposure`) are kept for B4b/B7b; the 5 EV spread, the different
camera (1e-4) and the focus-stack upright size checks are in place; `toolFrame` resets, keeps noise
reduction, demosaic and lens, applies the reference's light as Custom and the frame's Exposure; the
open shot's document is used only in apply settings and linear; the specs carry the capture group
only, no snapshot, no filter, `Refuse`, and linear at the tool's depth (float by default, as the
user decided). Everything is pure, with no shared state, so there is no threading or lifetime issue
(`SidecarWatch` holds a reference to a log that outlives it by construction). Existing behaviour is
unchanged (only the two build lists change). Size (about 570 lines of production, 530 of tests) is
close to the plan's 550. Nothing else needs an architect's decision.

## B4 — Frame modes: capture exposure, preflight and frame recipes (round 2)

Scope: the same files as round 1 (`include/ExternalToolRun.h`, `src/core/ExternalToolRun.cpp`,
`tests/test_ExternalToolRun.cpp`, the two `CMakeLists.txt`) and the plan edits in
`docs/ideas/external-tools-hook-plan.md`. I checked them against the hook plan (B4, "White balance",
Risks, answered questions and review resolutions), ADR 062–064 and plan-steps-2.json. I did not run
the suites again (they pass) or check the format.

**Verdict: ready to commit.** Every round 1 finding is resolved or accepted. What remains is small.

Round 1 status:
- 1 (false "beyond the range" warning): fixed. The check now compares `wanted` with the range in
  double and prints `{:+.2f}`. A new test uses an inexact headroom (1/60 s against 1/100 s, reference
  at +0.3) and checks for no warning. The clamped case checks "+5.50" and "set to +5.00".
- 2 (lens-corrections notice): implemented. The plan records the decision under B4, and B8/B10
  list the notice. The notice is a `FramePlan::warnings` entry for RAW frames of a panorama in apply
  settings or linear, not a problem. Tests cover both modes, a PNG frame, focus stack, custom,
  ignore settings and original.
- 3 (As Shot white balance): the plan's "White balance" paragraph and test wording now name the
  applied multipliers. The test compares with `temperatureForGains(appliedMultipliers)` and checks
  that `whiteBalanceDelta` of the reference's own `toolFrame` is unity (1e-3).
- 4 (missing tests): added. Linear reads the EXIF beside an open document (`exif-32x24.dng`). An
  unreadable sidecar gives `SidecarUnreadable` in apply settings and linear, and none in ignore
  settings. Ignore settings opens a PNG at the identity. The `toolFrame` lens/demosaic test now says
  in a comment that the negative survives `resetState`.
- 6 (`captureFields` brief): fixed.

Findings, most severe first:

1. **Low: the lens notice tests `lens.any()`, but vignetting causes the seams.**
   `noteUncorrectedLenses` (`ExternalToolRun.cpp`) skips a frame when any correction is on. Risks,
   "Frames without lens corrections", blames uncorrected vignetting ("the preset does no photometric
   optimisation"). A frame with only distortion or lateral CA on, `vignettingAmount == 0`, therefore
   gets no notice, yet it will seam. Fix: test `negative().lens.vignettingAmount > 0.0F`, or keep
   `any()` and word the plan to match. Add a frame with only `distortion = true` to the test, which
   at present only distinguishes "vignetting on" from "nothing on".
2. **Low (accepted in round 1, recorded for B11): the As Shot round trip is exact only inside the
   modelled range.** `referenceLight` clamps to 2000–12000 K and ±150 tint. `whiteBalanceGains`
   would clamp anyway, so the clamp only states what rendering already does. The effect: a
   reference whose applied light lies outside that range (very warm tungsten or candle light, strong
   LED tints) renders as Custom with a different colour than the user saw, and so does the merge.
   The unity test passes because the `warmwb` fixture lies inside the range. If this matters,
   carry the reference's camera-channel gains in `FramePlan` instead of a temperature; one camera
   makes them valid for every frame. Otherwise mention it in the B11 documentation.
3. **Nit: `toolFrame` finds a frame by its path.** `toolFrame` looks a frame up by `lexically_normal()` path. If
   the plan holds an absolute path and the export batch's photo a relative one, or the other way
   round, `toolFrame` throws "not in the plan". B7 builds both from the same `ToolFrameInput`, so
   this cannot happen today. A line in B7 ("the edit is built from the plan's own paths") would keep
   it that way.
4. **Nit: include order (round 1, finding 5, unchanged).** `ExternalToolRun.cpp` sorts its own
   `<ExternalToolRun.h>` among the public headers instead of in a first group of its own. This
   matches other core files but not CLAUDE.md as written. Leave it for a code-base-wide pass.
5. **Nit: the plan says the architect settled the lens notice (2026-12-21).** The content is
   sound and matches Risks. The orchestrator should confirm that the architect, and not the
   implementer, made that call.

Otherwise as in round 1. The step is pure and holds no shared state, so there is no threading or
lifetime issue. Existing behaviour is unchanged: only the build lists and the plan change. The
public API sits in `arraw` with `///` briefs in the agreed forms. Linear specs default to float
through `ExternalTool::linearDepth = 32`, as the user decided. Size: about 600 lines of production
and 640 of tests, a little over the plan's 550, which is fine for the added notice and tests. Nothing
needs an architect's decision beyond confirming finding 5.

## B4b — Capture overrides in exported metadata (round 1)

Scope: `git diff HEAD` (6 files, +177/−1, no untracked files) against the B4b entry of
`docs/ideas/external-tools-hook-plan.md`, ADR 063 (two overrides) and plan-steps-2.json. The shape
matches the plan: `CaptureOverrides` with five optionals, `ExportMetadata::overrides`,
`ExportItem::captureOverrides` passed on by `exportPhoto`, applied only inside the capture group,
and the five planned tests are present. The DNG path also goes through `embedMetadata`, so the
result DNG (B6) will get the overrides. `just format-check` is clean.

1. **Medium (correctness): an ISO override is appended to an XMP ISO, not written over it.**
   `setCapture` updates the XMP twin with `xmp[tag.xmp] = value.toString()`.
   `Xmp.exif.ISOSpeedRatings` is an `rdf:Seq`. Assigning a string to an existing
   `XmpArrayValue` calls `read()`, and `read()` does `push_back`. Checked against exiv2 0.28.8:
   a source with XMP ISO `100` plus an override of 3200 gives `"100, 3200"` (count 2). This
   happens when the source has the ISO only in XMP (a TIFF or JPEG frame from another tool, in
   the apply-settings or ignore-settings modes). The EXIF tag is right, so `readExif` and the
   tests see nothing wrong. Readers that look at XMP (Lightroom, `pto_gen` through exiv2 when
   there is no EXIF) get a list, or the old value first. Fixes: (a) erase the XMP datum, then
   add it again (`copyXmp` already does erase-then-add); (b) build the XMP value with
   `Exiv2::Value::create(XmpProperties::propertyType(key))` and `setValue` it. Add a test that
   uses a source with XMP-only capture facts (this also covers the untested XMP branch, see 4).

2. **Low (behaviour): an explicit `FocalLengthIn35mmFilm = 0` blocks the override.** EXIF
   defines 0 as "unknown", and some cameras write it. The check `has` treats any present tag as
   "the source has one", so a 0 is kept. `pto_gen` then still guesses 50° for exactly the frames
   B4b is meant to help (plan, Risks: "`pto_gen` guesses 50° without a focal length"). Options:
   (a) treat a missing tag and a zero value the same; (b) keep the current rule and note it in
   the plan as accepted. (a) is one line and matches the plan's intent ("when the source has
   none").

3. **Low (consistency): the 35 mm override always adds an XMP property; the other overrides add
   one only when the output already has XMP.** `applyOverrides` writes `xmp[tag.xmp]` for 35 mm
   without checking first. So an EXIF-only DNG or TIFF gets an XMP packet just for this one
   property, which the capture group would otherwise never add (`addCapture` writes XMP only
   when the source has no EXIF). Using `setCapture` for this branch too would fix it and make
   the function shorter.

4. **Low (tests): two promised behaviours are not tested.**
   - "Applied with the capture group only" (plan B4b): no test exports with
     `selection.capture = false` and overrides set, to check that nothing is written. This is
     the guard that keeps ordinary exports unchanged.
   - The XMP-twin branch of `setCapture` never runs in the tests, because both fixtures carry
     EXIF. That is why finding 1 goes unseen.

   Also, "Without overrides, the metadata is unchanged" compares the export with the source,
   not with what the export wrote before this change. That is acceptable, since the capture
   copy is unchanged, but it is a weaker statement than the title.

5. **Nit (over-engineering): `captureTag(std::string_view)` searches `captureTags` by string and
   throws `std::logic_error`.** It is only used with literal keys a few lines below. Simpler
   options: pass the EXIF and XMP keys directly (`setCapture(exif, xmp, "Exif.Photo.FNumber",
   "Xmp.exif.FNumber", value)`), or use a small table of override rows. Either removes the
   runtime lookup and the throw that can never fire.

6. **Nit (precision and range):** `rational()` goes through `float`
   (`floatToRationalCast(float)`), so 1/3 s becomes 333333/1000000. That is harmless for `Eev`
   (relative error below 1e-6). However, B4's `CaptureExposure` already holds
   `std::optional<URational>` and `std::optional<std::uint32_t>`, so B6 will have to turn exact
   rationals into `double` and then back into approximate rationals. Typing `CaptureOverrides`
   as `URational`/`std::uint32_t`, like `CaptureExposure` and `ExifInfo`, keeps the camera's exact
   values and makes the conversions unnecessary. ISO is silently
   clamped to 65535. EXIF 2.3 says to write 65535 and put the real value in
   `Exif.Photo.StandardOutputSensitivity`/`ISOSpeed`, but no supported camera exceeds that
   today, so this is a comment at most. Zero or negative overrides are not rejected. They come
   from `planFrames`, which already validates them, so this is fine.

Style: public types are in `arraw`, briefs use the agreed forms (`any()` is a boolean
"Whether ..."), includes are grouped correctly (`<ExifInfo.h>` is public, angle brackets),
`<algorithm>` was added for `std::clamp`. No threading or lifetime concerns: the overrides are
plain values copied into `ExportMetadata`. There is no behaviour change for ordinary exports,
because `any()` is false by default. Size: about 180 lines against the planned 250.

Verdict: fix 1 (with its test) before B6 relies on the overrides. 2 and 3 are one-line changes
worth doing now. The rest is optional.

## B4b — Capture overrides in exported metadata (round 2)

Scope: `git diff HEAD` (6 code files, about +275/−1, no untracked files) against B4b in
`external-tools-hook-plan.md`, ADR 063 and plan-steps-2.json. `just format-check` is clean.

Round 1 status: all addressed.
- 1 (XMP ISO appended): fixed. `setCapture` erases the XMP twin and adds it again. The new test
  "An override replaces the source's XMP-only capture values" checks `count() == 1` and all
  four values.
- 2 (35 mm = 0 blocks the override): fixed in `hasFocalLength35`, for both EXIF and XMP, and
  tested.
- 3 (35 mm always added XMP): fixed. It goes through `setCapture` now.
- 4 (missing tests): the test with the capture group off and the XMP-branch test are added.
- 5 (string lookup that throws): replaced by `constexpr CaptureTag` constants.
- 6 (float rationals): `CaptureOverrides` uses `URational`/`std::uint32_t`, matching
  `CaptureExposure`, so B6 can pass the values through exactly. An exact round-trip test is
  added.

There is no behaviour change for ordinary exports: `any()` is false by default, the Python
binding and the other callers use the default, and the DNG path goes through `embedMetadata`
too. No threading or lifetime concerns, since the overrides are plain values.

Findings, most severe first. None blocks the commit.

1. **Low (tests): the "source's own 35 mm wins" rule is only tested through EXIF.**
   `hasFocalLength35` also respects an XMP-only `Xmp.exif.FocalLengthIn35mmFilm`, for a TIFF or
   JPEG frame from another tool in the ignore-settings or apply-settings modes, but no test
   covers that. Adding `FocalLengthIn35mmFilm = "85"` to the XMP-only fixture of the existing
   test and checking that 85 survives would cover it.

2. **Nit (consistency): the other exposure facts of the source are left in place.**
   `ExposureBiasValue`, `ExposureProgram`, `ExposureMode` and `SensitivityType` are still copied
   from the source next to the replaced triple. `pto_gen`/`nona` work from the triple, so this is
   harmless for B7. Options: (a) accept it and say so in the `CaptureOverrides` brief ("only these
   tags change"), or (b) leave out `ExposureBiasValue` when an exposure override is set. I
   recommend (a).

3. **Nit (range): an ISO above 65535 is silently clamped.** It is documented in the brief, and
   `readExif` reads only `ISOSpeedRatings` too, so a round trip stays consistent with itself. EXIF
   2.3 would add `RecommendedExposureIndex`/`ISOSpeed` for these values. That can wait until a
   supported camera needs it.

4. **Nit (duplication): the five `constexpr CaptureTag` constants repeat strings from
   `captureTags`.** That is acceptable at this size. Alternatively, `addCapture` and
   `applyOverrides` could share the rows if the table ever grows.

5. **Nit (tests): "An exact exposure override round-trips" mostly repeats the exposure-override
   test.** Its added value is only 28/10 for FNumber, which is not reduced. It could be folded
   into the test above. "Without overrides, the metadata is unchanged" still compares the export
   with the source (accepted in round 1).

Style: everything is in `arraw`, the briefs use the agreed forms (`hasFocalLength35`/`any()`
start with "Whether"), and the includes are grouped correctly (`<ExifInfo.h>` is public, and
`<algorithm>` is for `std::min`). Size: about 100 lines of production code and 175 of tests,
close to the planned 250.

Verdict: ready to commit. Finding 1 is a two-line test addition worth making now. The rest is
optional.

## B5 — Running a step: process helper and fake tool (round 1)

Reviewed: `src/core/ToolProcess.{h,cpp}`, `tests/support/FakeTool.cpp`, `tests/test_ToolProcess.cpp`,
`CMakeLists.txt`, `tests/CMakeLists.txt`, against plan B5 and ADR 063 §8. No severe correctness bug
found. The process code does what the plan asks: no shell, UTF-8 arguments, the environment
inherited, merged output appended to the log between a header and a footer, a 100 ms poll for
cancellation, then terminate, kill after 2 s, and on Windows `cmd /d /s /c` only after
`cmdStepProblem` passes. I checked separately that a `QProcess` started and waited on from a plain
`std::thread`, with or without a `QCoreApplication`, works and prints no warnings (Qt 6, Linux), so
running steps on the app's `std::jthread` workers is fine.

1. **Medium: cancelling does not reach the program's children.** `terminate()`/`kill()` signal
   only the direct child. A user script (the plan sends longer pipelines there, ADR 063 §2) or any
   Windows `.bat`/`.cmd` step (always `cmd.exe` → the batch → `enblend.exe`) leaves the
   grandchild running after `runToolStep` returns `cancelled`. It keeps writing into the working
   folder and `tool.log`, which the caller is about to delete (ADR 063 §8). On Windows it also
   holds handles that make the deletion fail. Options: (a) on POSIX, start the child in its own
   process group (`QProcess::setChildProcessModifier` → `setpgid(0, 0)`) and signal `-pid`; on
   Windows, assign the child to a Job object with `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`, about 30
   lines each side; (b) document the limit in the ADR and in `runToolStep`'s comment, and make the
   later deletion tolerate failure (it has to anyway). (a) is the right fix and fits this step. If
   it is postponed, at least do (b) now and add an open item to the plan.
2. **Low: no test for a crash.** "Crashed" is one of the three failure paths ADR 063 §8 names,
   but the fake tool has no command that crashes, so the `CrashExit` branch, its message and its
   footer are never run. Add `crash` (`std::abort()`) to `arraw-fake-tool` and a case that checks
   `crashed`, `!succeeded()`, the message and `== Crashed`. Related: on Windows a real crash
   (an access violation) comes back from `QProcess` as `NormalExit` with code `0xC0000005`
   (a negative `int`), so it is reported as "exited with code -1073741819", not as a crash. That is
   acceptable, but `ToolStepResult::crashed`'s comment should say it means a signal on POSIX.
3. **Low: the header test depends on the build path.** "stdout and stderr go to the log" looks for
   `ARRAW_FAKE_TOOL " args …"` verbatim. `shownCommand` quotes a part that holds a blank, quote or
   backslash, so a build folder with a space (`C:/Users/Jan Doe/...` is common on Windows) fails
   the test. Use `shownCommand`'s quoting in the expectation, or check only the text after the
   program.
4. **Low: Windows test paths go through `generic_string()`.** On Windows that converts to the ANSI
   code page, not UTF-8. It throws, or gives a wrong path, when the temporary folder holds
   non-ANSI characters (a user name, say), and `runToolStep` expects UTF-8. Use `u8string()`
   through a small `utf8Of(path)` helper. This affects the two `[windows]` cases and "A program
   that does not exist".
5. **Low: no case runs the step on a worker thread.** The plan marks the step risky for
   "cancellation from another thread". The slow test cancels from a `jthread`, but the step itself
   runs on the test's main thread, which owns the `QCoreApplication`. In the app and the CLI the
   step will run on a worker. A variant that calls `runToolStep` inside a `std::jthread` and
   cancels from the main thread costs about 10 lines and pins the behaviour I checked by hand.
6. **Nit: relative program paths resolve differently per platform.** On POSIX Qt runs `exec` after
   `chdir`, so `./x` is relative to `workdir`. On Windows `CreateProcess` resolves it against
   Arraw's own current folder. The header says "a path or a name looked up in PATH". Either say
   programs are expected to be absolute (B1/B2 resolve them) or resolve a relative path against
   `workdir` before starting it.
7. **Nit: on Windows the log header doubles every backslash.** `shownCommand` quotes and escapes
   `\`, so `C:\Tools\enfuse.exe` shows as `"C:\\Tools\\enfuse.exe"`. On Windows, quote only for
   blanks and leave backslashes alone. Or escape only `"`, since no shell will parse this line.
8. **Nit: the destructor may still block.** If `kill()` is followed by a failed
   `waitForFinished(2000)` (the process is stuck in the kernel), `~QProcess` warns, kills again and
   waits up to 30 s. That contradicts "returns at once" in the header comment. Either call
   `process.waitForFinished(-1)` after the kill or soften the comment.
9. **Nit: style.** `FakeTool.cpp` uses `std::size_t` without `<cstddef>`. The file-scope constants
   in `ToolProcess.cpp` use plain `///` briefs while the functions use `@brief`. Both are allowed,
   but the file mixes them. Includes, quote/angle choice, the `arraw` namespace and the brief
   grammar are otherwise correct.
10. **Nit: size.** About 380 lines of production code plus about 420 of fake tool and tests, against
    "about 450 lines". Nothing looks over-engineered: the `cmd` helpers are public only so that
    they can be tested on every platform, which is reasonable. Record the overrun.

Verdict: acceptable after finding 1 is fixed, or explicitly deferred with (b). Findings 2 to 5 are
small test changes worth making in the same round.

## B5 — Running a step: process helper and fake tool (round 2)

Reviewed: the uncommitted `src/core/ToolProcess.{h,cpp}`, `tests/support/FakeTool.cpp`,
`tests/test_ToolProcess.cpp`, `CMakeLists.txt`, `tests/CMakeLists.txt` and the plan's new open
items, against plan B5 and ADR 063 §8. `just format-check` passes.

Round 1 resolved: 1 (POSIX steps lead their own process group and cancel ends the whole group; the
Windows limit is documented in the header, in `endProcess` and as open item 1; B7a has a test for a
folder that cannot be deleted), 2 (`crash` command and test), 3 (header test uses `EndsWith`),
4 (`u8string` in tests), 5 (worker-thread cancel test), 9 (`<cstddef>`). I found no correctness bug
that blocks the step.

1. **Low: open item 2 is not in B8's step entry, and it covers only SIGINT.** B8's body (plan
   lines for `tool run` and its tests) does not mention turning a signal into a cancel, so it is
   likely to be missed. Because the step now runs in a background process group, closing the
   terminal (SIGHUP) or `kill <cli-pid>` (SIGTERM) also leaves the tool running, orphaned, after
   the CLI dies. Before B5 the terminal's signals reached it. Options: (a) add to B8 "SIGINT,
   SIGTERM and SIGHUP cancel the run", with a `[slow]` POSIX test; (b) have `runToolStep`'s caller
   in the CLI install the handler (same thing, placed in B7a). (a) is enough.
2. **Low: the POSIX `endProcess` has no fallback, and the call can still block up to 30 s.**
   `::kill(-pid, …)` return values are ignored. If the group signal fails (for example, `setpgid`
   did not take effect), nothing is signalled, both waits time out, and `~QProcess` warns, kills
   and waits up to another 30 s. Round 1 finding 8 still applies to the header's "returns once the
   program has ended or the wait after the kill has run out". Fix: if `::kill(-pid, SIGTERM)`
   fails, use `process.terminate()`/`kill()`; after the last wait, call `process.kill()` and
   `waitForFinished(-1)`, or soften the comment.
3. **Low: the child-process test assumes that PID 1 reaps orphans.** "Cancelling also ends the
   children of the program" treats the child as gone only when `kill(pid, 0)` fails with `ESRCH`.
   In a container whose PID 1 does not reap adopted children (Docker without `--init`, PID 1 a
   plain program), the killed `sleep` stays a zombie and the test fails, even though the code
   works. On Linux, also count a `Z` state in `/proc/<pid>/stat` as gone.
4. **Low: the log tail's byte limit is untested.** `readEnd` cuts at 4096 bytes and drops the
   first, partial line. No case reaches that limit: `fail 3 50` writes about 400 bytes. Add a case
   with `args` and an argument of about 5000 characters followed by short ones. It should check
   that the tail starts on a whole line and is at most 4096 bytes.
5. **Nit: round 1 findings 6 and 7 are neither fixed nor recorded.** A relative program path still
   resolves against `workdir` on POSIX and against Arraw's own current folder on Windows, while the
   header says "a path or a name looked up in PATH". `shownCommand` still doubles every backslash
   of a Windows path in the log header. Either fix them (resolve relative programs against
   `workdir`, or require absolute ones; escape only `"`) or say in the plan that they are
   accepted.
6. **Nit: `crash` can leave a core dump each run.** `std::abort()` writes `core` into the
   temporary folder when `ulimit -c` allows it, or adds a systemd-coredump/apport entry every time
   the suite runs. In the fake tool, set `RLIMIT_CORE` to 0 before `abort()` (POSIX only).
7. **Nit: a group SIGKILL after the leader is reaped.** When the program ends within the
   SIGTERM grace, `waitForFinished` has already reaped it before `::kill(-pid, SIGKILL)`. If no
   member of the group is left, the number could in theory have been reused by a new session or
   group leader. The window is microseconds and needs PID wrap-around, so this is acceptable. A
   one-line comment would help.
8. **Nit: size.** About 390 lines of production code plus about 530 of fake tool and tests, against
   "about 450 lines". Recorded in round 1; nothing is over-engineered.

Style: includes (quote/angle choice and groups), `arraw` namespace and Doxygen brief forms are
correct. No behaviour outside the new files changes, apart from the new test target.

Verdict: acceptable. Make findings 1 (a plan edit) and 2 (a few lines) before committing. Findings
3 and 4 are small test changes.

## B6 — The result's sidecar: provenance and initial state (round 1)

Scope: uncommitted `include/Sidecar.h`, `src/core/Sidecar.cpp`, `tests/test_Sidecar.cpp`, checked
against external-tools-hook-plan.md (B6, "The linear result", review resolutions, architect answer
3), ADR 063 section 7 and ADR 051. About 330 lines. All eight planned tests are present.

1. **Arraw's own provenance is reported as another tool's content.** `foreignNamespacesIn` counts
   every namespace except the ones `isOwnNamespace` lists, and `xmpMM` is not on that list. So
   every result sidecar now reads with `others = [{xmpMM, 1 property}]`, and `arraw info` prints
   "other tools: ... (xmpMM:, 1 property)" for a file only arraw wrote. That panel exists to show
   what other programs put in the file. Fixes: (a) in `foreignNamespacesIn`, skip
   `xmpMM:Ingredients` (the only property arraw writes in that namespace), so a real Lightroom
   `xmpMM:DocumentID` is still counted; or (b) add `mediaNamespace` to `isOwnNamespace`, which is
   simpler but hides other tools' xmpMM content. Test: in "Provenance written and read back is the
   same", check `contents->others.empty()`.

2. **Sources outside the result's folder are stored absolute, but ADR 063 section 7 and the plan
   say "relative to the result".** `setProvenance` makes a path relative only when it sits under
   the folder, and keeps anything else absolute, such as `../raw/a.dng`. The header documents
   this, but neither the ADR nor the plan does, and a moved tree then loses its links. Fixes:
   (a) always write the relative path, `..` included, when both paths share a root (on Windows,
   absolute only across drives); or (b) keep the current rule and amend ADR 063 section 7 and B6
   to say so. Either is fine; the code and the ADR should agree.

3. **The relative path comes from paths that were never normalised.** `folder` is
   `absolute(result).parent_path()` and goes straight to `lexically_relative`. Take a result path
   `./out/IMG.dng` and a source `/cwd/out/a.dng`: the relative path comes out as `../out/a.dng`,
   so the source is stored absolute. Windows drive-letter case (`C:` against `c:`) does the same.
   Fix: apply `lexically_normal()` to both paths first (or `weakly_canonical`). Test with a
   result path that contains `.` or `..`.

4. **`derivedBy` is filed under `isSnapshotProperty`.** Its only job there is to keep
   `readUnknownKeys` from warning, but that function's brief says the list is the snapshot and
   active-state keys (ADR 056). Fix: add an `isProvenanceProperty`, or list the key in
   `readUnknownKeys` directly, so the predicate still says what it holds.

5. **The header promises more than the code does.** "As ::arraw::writeSidecar does" is not quite
   true: `writeResultSidecar` passes `nullptr` for the negative settings and the marks, so a
   result `Photo` with a non-default negative or with marks loses them. That is harmless for B7b
   (a fresh DNG with default negative and no marks), but say so ("the develop state only, not the
   negative or marks"), or pass `&negative` as `writeActive` does. In the same comment, relative
   sources are "kept as given" with no word on what they are relative to. Say that the caller
   passes absolute paths, or paths already relative to the result's folder.

6. **Some behaviour has no test.**
   - The Seq/Alt reading that the code comment claims.
   - A non-ASCII source path and a tool name with XML metacharacters (`&`, `"`), both written and
     read back. `toStdString`/`fromStdString` are UTF-8 in Qt 6, so this only pins it down.
   - A pre-existing non-XMP or newer-version sidecar. `updateSidecar` rejects these before the
     callback, so the error message does not say the sidecar "exists". The behaviour is right; a
     test would pin the throw.
   - "Frozen fixtures read without provenance" only checks `!provenance`. The plan's wording,
     "still read unchanged", is met by the existing version tests, so this is acceptable.

7. **Nit: `setProvenance` is more general than B6 needs.** It first removes any `derivedBy` and
   `Ingredients`, but its only caller runs on a sidecar that was just created. That is harmless
   and makes a later "re-derive" possible, but the comment could say it does not depend on a
   fresh file.

Correct as planned: the refusal runs under the sibling lock and comes after the existence check,
and the user's sidecar stays byte-identical (tested). The version is not bumped. `xmpMM` and
`stRef` are declared on the home description, and the write uses `rdf:parseType="Resource"`
items in an `rdf:Bag` with `/` separators. Reading accepts the three RDF spellings and skips items
without a path. Develop writes and marks writes keep both keys (tested). With `withState=false`
the sidecar gets `activeStatePresent=False`, so the result starts from its kind's defaults. With
`true` it gets the photo's state, ready for B7b's Exposure, base look and NR-off. There are no
threading or lifetime concerns: everything runs synchronously under the lock. Style: includes are
unchanged, the public types are in `arraw`, and the briefs use noun forms for types and fields and
verb forms for functions.

Verdict: acceptable after findings 1 and 2. Finding 3 is a few lines. The rest are optional.

## B6 — The result's sidecar: provenance and initial state (round 2)

Scope: uncommitted `include/Sidecar.h`, `src/core/Sidecar.cpp`, `tests/test_Sidecar.cpp`, checked
against external-tools-hook-plan.md B6, ADR 063 section 7 and ADR 051, and against round 1.

Round 1 status. Finding 1 is fixed: `foreignNamespacesIn` skips `xmpMM:Ingredients` only, and two
tests pin it, one with `others.empty()` and one where a foreign `xmpMM:DocumentID` is still
counted. Finding 2 is fixed with option (a): sources get `..` relative paths and stay absolute
only when there is no shared root, which matches ADR 063 section 7 ("relative to the result").
Finding 3 is fixed: both paths go through `lexically_normal`, and a test covers a result path with
`.` and `..`. Finding 4 is fixed with `isProvenanceProperty`. Finding 5 is fixed: the header says
the write covers the develop state only, not the negative or the marks, and says what relative
sources are relative to. Finding 6 is mostly done: there are now tests for Seq order, non-ASCII
paths and XML metacharacters. No blocking issue is left.

1. **Minor: a few cases are still untested.**
   - Refusal when the existing sidecar is not XMP, or is a newer version. `updateSidecar` throws
     before the callback runs, so the message is "not XMP" or "is version N", not "exists". The
     behaviour is right (the header only says the error names the file), but no test pins it.
     Add one `CHECK_THROWS_AS` that also checks the bytes are unchanged.
   - A provenance with a tool and no sources: this writes `arraw:derivedBy` and no Ingredients,
     and reads back as present with empty `sources`. The writer allows it; one line in the
     round-trip test would cover it.

2. **Minor: the existence check uses `is_regular_file`.** That check comes from `updateSidecar`.
   A dangling symlink, or a symlink to an unreadable target, counts as "not existing", so the
   result's write goes ahead and `QSaveFile` replaces or follows the link. The contract says
   "never over one that exists". Fix: in `writeResultSidecar`, also refuse when
   `std::filesystem::exists(std::filesystem::symlink_status(path))` holds. Alternatively, accept
   this as an edge case shared with every other writer and say so. A directory at that path
   fails at `QSaveFile` anyway.

3. **Minor: a relative path can be wrong when the result's folder is reached through a symlink.**
   `lexically_relative` works on strings, so with `/a -> /x/y/z`, a result at `/a/out.dng` and a
   source at `/b/s.dng` store `../b/s.dng`. That is right when a reader resolves `..` on the
   string, and wrong when it resolves `..` on the real folder (it gives `/x/y/b/s.dng`). No
   choice is right for both kinds of reader. Options: (a) keep it and add one sentence to the
   `Provenance` brief saying paths resolve against the result's path as spelled; (b) canonicalise
   both paths with `weakly_canonical`, which is right for readers that resolve on the real
   folder. Neither is needed for B6. Windows drive-letter case (`C:` against `c:`) falls back to
   absolute, which is safe.

4. **Nit: `isIngredients` spells out the xmpMM URI as a literal.** The new constant
   `mediaNamespace` is declared above it. Use the constant so the reader and the writer cannot
   drift apart.

5. **Nit: `ingredientPathIn` builds `holders` in an immediately invoked lambda.** A plain loop
   that fills a local vector reads more directly. The `const` it gains is not worth the
   indirection.

6. **Nit: `writeResultSidecar` copies `result.state()` even when `withState` is false.** This
   costs almost nothing. Moving the copy inside `if (withState)` (by reference) would make the
   intent clearer.

Correct as planned: the public API is exactly B6's (`Provenance`, `SidecarContents::provenance`,
`writeResultSidecar(const Photo&, const Provenance&, bool)`), with `operator==` defaulted. The
refusal runs under the sibling lock, inside the change callback, before anything is written. A
user's sidecar or an earlier result sidecar stays byte-identical (tested). The version is not
bumped, and the frozen fixtures read without provenance. Develop and marks writes keep both keys
(tested). `Document::existed` is set for every writer but read only here, which is harmless. The
writer declares the prefixes on the home description and writes `rdf:parseType="Resource"` items
in an `rdf:Bag`. The reader accepts the attribute, nested-Description and parseType spellings, a
Seq or Alt in order, and skips items without a path. There are no threading or lifetime concerns:
everything is synchronous under the lock. Style: the includes are unchanged, the public types are
in `arraw`, the briefs use noun forms for types and fields and verb forms for functions, and the
comments use `///`. Formatting was not checked here because clang-format is not installed outside
the container; run `just format-check`.

Verdict: ready to commit. Findings 1 and 2 take a few lines each; the rest are optional.

## B7c — Placing the result (split from B7a) (round 1)

Scope: `src/core/ResultPlacement.{h,cpp}` (new), `tests/test_ResultPlacement.cpp` (new), the two
CMake lists. Checked against the plan's "Placing the result" and B7c, ADR 063 section 6, and the
step entry. The design matches the plan: a free stem compared case-insensitively with sidecars
included, a no-replace move (`link`/`unlink`, an `O_EXCL` placeholder, `MoveFileExW` without
replacement), a hidden copy across file systems, the next number when a name is taken meanwhile,
and the three seams. No behaviour outside the new files changes.

1. **Windows: non-ASCII stems are garbled (important on Windows, the secondary platform).**
   `firstFree` builds the name as `fs::path(stem + extension)` and `foldedName(fs::path(stem))`
   from a `std::string`. On Windows a narrow string is read in the ANSI code page, not UTF-8, so
   `Fotó-pano.dng` comes out mangled. Elsewhere core converts through `std::u8string`
   (`ToolProcess.cpp:55`, `ExternalToolStore.cpp:130`, `ExternalTools.cpp:375`). Fix: build the path
   from `std::u8string(stem.begin(), stem.end())`, and fold from the UTF-8 with
   `QString::fromUtf8`. `fail()` has a similar problem: `path.string()` can throw on Windows for
   names the code page can't represent, so use `u8string`. The test "Non-ASCII names are placed
   intact" compares `fs::path(stem + "-pano.dng")` and would hide the bug on Windows, because both
   sides are mangled the same way. Compare `placed.filename().u8string()` with a `u8"..."` literal.

2. **The test "A failed copy leaves no hidden file behind" never creates a hidden file (weak
   test).** The source is missing, so `copy_file` fails before it creates the destination. The
   `catch (...)` cleanup in `placeResult` is never tested. Fix: copy successfully, then fail later,
   e.g. with `seams.forceCopy = true` and a `beforeMove` that throws. Then check
   `hiddenCopies(dir) == 0` and that the source still exists.

3. **The real-second-file-system test may not test a second file system (weak test).** It
   assumes `/dev/shm` is a different mount from the `TempDir`. When `TMPDIR` is on `/dev/shm`, or
   `/dev/shm` is missing or read-only, the test passes through the plain link path or fails in
   `touch` (the `perms::none` check does not test whether the folder is writable). Compare
   `st_dev` of the two folders (or `stat` them) and `SKIP` when they match or the folder is not
   writable. The test also leaves `source` behind if a check fails. Separately, the file includes
   `<unistd.h>` and calls `::getpid` with no `#ifndef _WIN32` guard, so the test target does not
   compile on Windows. Other tests guard this (`test_FolderLister.cpp:33`). A random name, or a
   `TempDir` placed in the other folder, removes the need for `getpid`.

4. **Windows error codes are reported in the wrong category (minor).**
   `fail("cannot move", from, GetLastError())` wraps a Win32 code in `std::generic_category()`, so
   the message is unrelated to the real error. Use `std::system_category()` on Windows, for
   example by giving `fail` a `std::error_code`. Also, `<windows.h>` is included without the
   `WIN32_LEAN_AND_MEAN`/`NOMINMAX` guard that `RowBands.cpp` and `ThumbnailWorker.cpp` use.

5. **Missing test combinations (minor).** No test covers the copy path together with
   `noLinks` (hidden copy, then placeholder rename), an empty extension, or case folding of
   non-ASCII letters (e.g. `FOTÓ-PANO.TIF` taking `fotó-pano`). The last is where the `QString`
   folding actually matters. Each is a few lines.

6. **After a copy, a source that cannot be removed is ignored silently (nit).** The header says
   "it is gone afterwards", but `fs::remove(file, ignored)` drops the error. This does no harm in
   practice, because B7a deletes the working folder. Either document the exception ("best effort
   after a copy") or report it.

7. **Doxygen and include nits.**
   - `firstFree`'s brief mentions "@p first", but the parameter is `number`. It also returns a
     path and updates `number` in place. Something like "Gives the path of the first free name
     from @p number on, and updates @p number to it" would be clearer.
   - The briefs of the two `moveNoReplace` overloads are missing.
   - In the test, `touch` and `read` have no briefs, unlike `hiddenCopies`.
   - `<unistd.h>` sits in its own group between the repo-private and the Catch2 groups. As a
     system header it belongs with the standard group, or better under an `_WIN32` guard (see 3).
   - The header includes `<string>` and `<functional>` as it should. `<cerrno>`/`<cstdio>` in the
     .cpp are POSIX-only in use, which is fine.

Not findings, but checked:
- The retry loop re-lists the folder on each `Taken`, so a racing sidecar is seen too.
- A hidden copy is made at most once and removed on every throwing path.
- A second `EXDEV` throws instead of looping.
- `linksUnsupported` includes `EACCES`. That is harmless: the placeholder `open` then fails with
  the same error and reports it.
- Concurrent calls in the same folder are safe, because every create is exclusive.
- The film strip filters by extension, so `.arraw-result-*` is never listed.
- A stem with a dot in it may skip a name (an entry `a.b-x.tif` takes stem `a`). That only errs
  towards a higher number, which is acceptable.
- Size (about 210 + 45 + 190 lines) is within the step's budget. No over-engineering.

Verdict: fix 1 (or record Windows UTF-8 as an open item if Windows is out of scope for this
branch), and strengthen 2 and 3. The rest are optional.

## B7c — Placing the result (split from B7a) (round 2)

Scope: the same files as round 1. Checked against the plan's "Placing the result", step B7c, ADR
063 section 6 and the step entry. Every round 1 finding is resolved:
- UTF-8 paths go through `utf8Path`/`textOf`, and the non-ASCII test compares `u8string`s.
- The failed-copy test now makes a hidden copy and then fails.
- The second-file-system test compares `st_dev`, skips when it can't run, cleans up with a guard
  and no longer uses `getpid`.
- Win32 errors use `system_category`, and `<windows.h>` has the usual guards.
- The empty-extension, copy + no-links and non-ASCII case-folding tests are added.
- The ignored source removal after a copy is documented.
- The briefs are fixed.

`just format-check` is clean. No production code outside the new files changes. Nothing here
blocks the commit. All findings are minor or nits.

1. **macOS: names are compared without Unicode normalisation (minor, tertiary platform).**
   `foldedName` case-folds but does not normalise. APFS/HFS+ often store names in NFD, while a
   stem built from a typed or NFC name is NFC. A stale `fotó-pano.xmp` stored in NFD then does not
   take the NFC stem `fotó-pano`. The result is placed under that name, and the stale sidecar
   attaches to it, which is exactly what the plan's rule is there to stop. The no-replace move
   itself stays safe, because the file system reports `EEXIST`. Fix: fold
   `.normalized(QString::NormalizationForm_C).toCaseFolded()` on both sides (entries and the
   candidate stem), and add a test with an NFD entry and an NFC stem.

2. **The `noLinks` seam does nothing on Windows, and its brief doesn't say so (nit).**
   `moveNoReplace(..., bool)` ignores the flag there. On Windows, "Without hard links an exclusive
   placeholder keeps the name", "Copying and no links combine" and the `noLinks = true` pass of the
   race test therefore repeat the plain `MoveFileExW` path. Fix: say "POSIX only" in the seam's
   brief, or tag or skip those cases on `_WIN32`.

3. **A crash between the placeholder and the rename leaves an empty file under the result name
   (nit, inherent).** The no-links path creates a zero-byte placeholder first. If the process dies
   before the `rename`, a 0-byte `<stem><suffix>.<ext>` is left, and the film strip may list it.
   The design accepts this. A one-line note in the header would make the trade-off visible.

4. **Paths not tested (nit).** The fallback from a real `link` error (`linksUnsupported`) to the
   placeholder, and the `EXDEV` branch inside `movePlaceholder`, only run on real FAT or network
   mounts. That is acceptable. The "cannot move within" throw on a second `OtherFileSystem` has no
   test either, and a seam returning `EXDEV` twice would be needed for one, which is not worth it.
   Recording this is enough.

5. **Small simplifications (nit).**
   - `firstFree` keeps entries in a `std::set<QString>` that is only iterated, so a
     `std::vector` would do.
   - `firstFree` checks every entry for each number, which is O(entries × numbers). That is fine
     for photo folders, so leave it unless profiling says otherwise.

6. **Doxygen and test nits.**
   - The `MoveOutcome` brief "How one no-replace move ended." is a clause, not a noun form. Use
     "Outcome of one no-replace move."
   - The test helper `hiddenCopies` uses `filename().string()`. On Windows that throws for a name
     the ANSI code page cannot represent. No current test puts such a name next to a
     `hiddenCopies` call, but `u8string()` would be safer.

Checked, not findings:
- `directory_iterator` errors are `std::filesystem::filesystem_error`, which derives from
  `std::runtime_error`, so they match the `@throws` clause. A hidden copy is removed on that path
  too.
- The suffix is validated by `validateTool` (`safeNamePart`), so a `/` cannot reach `placeResult`
  through a tool. An empty stem plus an empty suffix would treat every dotfile as taken, but
  callers cannot produce that.
- The copy is made once and after the first listing. It never takes a stem itself, and a name
  taken while copying gives the next number.
- No shared state: every create is exclusive, and `hiddenName` uses a local `random_device`.
- A Windows case-only collision fails `MoveFileExW` with `ERROR_ALREADY_EXISTS`, which counts as
  Taken.
- The size (235 + 47 + 265) is over the "about 300" estimate, mostly in tests. That is justified,
  and the code is not over-engineered.

Verdict: ready to commit. Fix 1 now or record it as a macOS open item. 2 and 6 are one-liners.

## B7a — The run (non-linear modes) (round 1)

Reviewed: the uncommitted diff of `include/ExternalToolRun.h`, `src/core/ExternalToolRun.cpp`,
`tests/test_ExternalToolRun.cpp`, against external-tools-hook-plan.md (B7a, "The design in one
page", Review resolution, Open items of 2026-12-22), ADR 063 §5 and §8, and plan-steps-2.json B7a.
The sequence follows steps 1 to 9; validation, the duplicate check (`sameFileIn`, as the batch
does), the linear refusal, the per-phase `Renderer`, document only in apply settings, the
undeletable-folder warning and the cancel path are as planned. Threading and lifetimes are sound:
progress comes synchronously on the calling thread, `ToolRun` holds references only for the call,
the cancel channel is the only thing shared across threads.

1. **A hand-over failure deletes the working folder (important).** `handOver` throws
   `RunFailed{..., false}` for a failed copy (original) and for a frame the batch did not write,
   and the generic `catch (std::exception)` sets `keep_ = stepsStarted_`, so an exception from
   `Renderer`'s constructor or `runExportBatch` also deletes it. ADR 063 §5 says the folder is
   "**always kept on failure**", and plan step 9 says "Delete the working folder, unless the run
   failed or `keepWorkdir` is set". Worse, `finish()` uses `failed ? keep_ : job_.keepWorkdir`,
   so even `keepWorkdir = true` (the CLI's `--keep-workdir`) does not keep it: a user who
   debugs a frame that will not render loses the frames that did. The header documents this
   behaviour (`keepWorkdir` "after a success or a cancel"; "unless … a step or the import
   failed"), so it is a deliberate deviation, not one the plan allows. Fixes, either:
   (a) keep on every failure once the folder exists (`RunFailed` default in `handOver`,
   `keep_ = true` in the generic catch); only the free-space failure, which wrote nothing, may
   delete it; or (b) keep the current rule but honour `job_.keepWorkdir` on failure too
   (`keep_ || job_.keepWorkdir`) and record the deviation in the plan and ADR. (a) matches the
   ADR. Either way, add a test (a frame whose render fails, e.g. a corrupt second DNG that passes
   `readImageMetadata` in preflight, or a seam).

2. **The space estimate departs from ADR 063 §5 in two places (minor).** (a) The "plus 2 or 4
   when the source has transparency" is missing: rendered frames always count 6 bytes per pixel.
   (b) In original mode the destination's "pixels" are `file_size / 6`, so the destination need
   equals the sum (or largest) of the source files' sizes; for a compressed RAW that is several
   times less than the TIFF a custom tool will write (25 MB RAW, 24 MP, about 144 MB at 16-bit).
   It is best effort, but `readImageMetadata` (cheap, no sidecar) would give the real size;
   otherwise document the approximation.

3. **`makeWorkdir` can leave a folder behind (minor).** `std::filesystem::permissions` without an
   `error_code` throws on file systems that refuse it (some network or FAT mounts); the new
   folder has been created but `workdir_` is not yet assigned, so `finish()` never removes it and
   the run fails with a bare `filesystem_error` text. Use the `error_code` overload (ignore a
   failure) or assign `workdir_` before the call. Also, `create_directories(workRoot)` creates a
   missing `workRoot` that stays after a preflight-stage failure (acceptable, but worth a word in
   the header).

4. **Tests: gaps and a dead variable (minor).**
   - The free-space test records `asked` but never checks it; the destination check, the per-kind
     factor (4/3/2) and the original-mode estimate are untested. Check that `asked` holds the
     work root and the first source's folder, and add a case where only the destination falls
     short (the seam can answer per folder).
   - No test of a hand-over failure (see 1), nor of a cancel during hand-over (between frames),
     which goes through `checkCancelled` after the batch and the `ExportStatus::Cancelled`
     branch.
   - `CHECK(before.size() == 2)` in the original test checks the fixture, not the run.

5. **A result arraw cannot read loses its provenance (question).** `importResult` builds the
   sidecar's `Photo` from `readImageMetadata(placed)`; for an output arraw cannot read (a custom
   tool that writes `.exr` or `.psd`), it throws and the result stays without a sidecar, with a
   warning. In the non-linear modes the result is "taken as it is", so this may be fine, but then
   the provenance requirement (ADR 063 §7) silently does not hold. Options: (a) accept and
   document; (b) give `writeResultSidecar` a path-only entry for the non-state case; (c) refuse
   at `validateTool` time an extension arraw cannot import.

6. **Nits.**
   - Doxygen briefs missing on `ToolRun`'s constructor, `run()`, `report()`,
     `destinationFolder()` and the fields `RunFailed::message` / `RunFailed::step`.
   - `textOf` duplicates `fileNameOf` in the same file (`fileNameOf(p)` is
     `textOf(p.filename())`); keep one.
   - `estimateSpace` builds a `std::vector<FrameCost>` and then sums it in a second loop; one loop
     with three accumulators is shorter and drops `FrameCost`.
   - The first Importing report's label is the internal `result.tif`; the frame name or the tool
     name reads better to a user. Original mode's hand-over never reports fraction 1.0.
   - Include order: the file's own header `<ExternalToolRun.h>` is not in the first group
     (pre-existing; the new private group now sits above it). CLAUDE.md wants the own header
     first.
   - Size about 550 lines of code and header plus 540 of tests, over the "about 450"; the tests
     account for it, the code is not over-engineered.

Verdict: fix 1 (keep the working folder on a hand-over failure, or honour `keepWorkdir`, with a
test) before committing; 2 to 4 are small and can go in now; 5 needs a decision.

## B7a — The run (non-linear modes) (round 2)

Reviewed: the uncommitted diff of `include/ExternalToolRun.h`, `src/core/ExternalToolRun.cpp`,
`tests/test_ExternalToolRun.cpp` and the plan's new open question, against
external-tools-hook-plan.md (B7a, "The design in one page" steps 1 to 9, Review resolution, Open
items of 2026-12-22), ADR 063 §5 to §8 and plan-steps-2.json B7a.

Round 1 status: 1 (hand-over failure deleted the working folder) is **fixed**: every failure once
the folder exists keeps it (`failed || keepWorkdir`), and a copy failure is tested. 3 is fixed
(`permissions` with an `error_code`). 4 is mostly fixed (the seam's `asked` is checked, the 4/3/2
factors and a destination-only shortage are tested). 5 is recorded as open question 1 in the plan,
behaviour (a). The Importing label and original mode's final 1.0 fraction are fixed. Threading and
lifetimes remain sound: progress is synchronous on the calling thread, `ToolRun` holds references
for the call only, the `Renderer` lives in a block that ends before `runSteps`, and only the cancel
channel crosses threads. No behaviour the step promised not to change was changed; linear is
refused after the mode check, the document goes to the batch in apply settings only, nothing but
the listed `std::invalid_argument` cases throws.

No important findings.

1. **The apply-settings test does not check what its name promises (minor).** "hands over 16-bit
   Adobe RGB TIFFs" checks 16 bits only through `file_size >= 32*24*6` (a compressed 16-bit TIFF
   could fail it, a larger 8-bit file could pass it) and Adobe RGB not at all. Check
   `readImageMetadata(first).encoding` against Adobe RGB and `loadImage(first).format()` is
   `RgbU16` (or `RgbaU16`).

2. **Two hand-over paths remain untested (minor; round 1, 4).** (a) A rendered frame the batch did
   not write (`file.status != Written`): only original mode's copy failure is covered, so the
   `RunFailed{"could not hand over …"}` branch and its kept folder are not. A corrupt second DNG
   that passes `readImageMetadata` in preflight, or a frame whose destination is pre-created
   (`CollisionPolicy::Refuse`) through `onProgress`, would reach it. (b) A cancel during hand-over
   (between frames, from `onProgress` in `HandingOver`): neither `checkCancelled` after the batch
   nor the `ExportStatus::Cancelled` branch is exercised, nor original mode's per-frame check.

3. **The space estimate still departs from ADR 063 §5 (minor; round 1, 2, not addressed).**
   (a) In original mode the destination's need is `6 × (file_size / 6)`, i.e. the source file's
   size: for a 25 MB compressed RAW of 24 MP the expected 16-bit result is about 144 MB, six times
   more. `readImageMetadata` is cheap and gives the real size. (b) Transparency (+2 bytes per
   pixel) is not counted. The comment that says so sits in the original-mode branch, where file
   sizes already include it; it belongs to the rendered branch. Either fix, or say "approximate"
   for both in the header's best-effort sentence. Best effort, so not blocking.

4. **A throwing `onProgress` after the placement gives a contradictory result (nit).** The two
   Importing reports run after `result_.result` is set; if the callback throws a
   `std::exception`, the generic catch sets `error`, so `succeeded()` is true, `error` is
   non-empty (the header says it is empty after a success) and the folder is kept. Either say in
   the header that `onProgress` must not throw, or set `result_.result = placed` after the last
   report (the placed file then remains beside the source, named in the error).

5. **Nits.**
   - Doxygen: the fields of `FrameCost` (`bytes`, `pixels`) and `SpaceNeeded` (`workdir`,
     `destination`) and `ToolRun`'s data members have no briefs. `FrameCost` is only used inside
     `estimateSpace` and could go (one loop, three accumulators; round 1).
   - Include order: the own header `<ExternalToolRun.h>` is neither first nor quoted, as CLAUDE.md
     asks. Pre-existing and the same in other `src/core` files with a public header (e.g.
     `ExportBatch.cpp`), so a project-wide question, not one for this step.
   - `prepare` opens every frame (`openPhoto`, sidecar included) and `runExportBatch` opens them
     again; harmless, but worth a word if hand-over of many large frames ever feels slow.
   - Size: about 570 lines of code and header plus 620 of tests, over the plan's "about 450"; the
     code is not over-engineered, the tests account for most of it.

Verdict: ready to commit. 1 and 2 are small test additions worth doing now; 3 can be fixed or
documented; 4 and 5 are optional.

## B7b — The linear result (round 1)

Reviewed: the uncommitted diff of `include/ExternalToolRun.h`, `src/core/ExternalToolRun.cpp`,
`tests/test_ExternalToolRun.cpp`, against external-tools-hook-plan.md ("Linear frames", "The linear
result", B7b, the answered questions and Review resolution), linear-dng-plan.md, ADR 063 §2 and §3,
ADR 064 (linear DNG, BaselineExposure ignored on read) and plan-steps-2.json B7b.

The step does what the plan asks: linear frames go through the batch with `toolFrame` as the edit
and the darkest triple (plus the 35 mm focal length when the file has none) as per-item capture
overrides; the output is read with `readLinearTiff` in `linearEncodingOf(reference, toolFrame(reference))`,
the same encoding the reference frame was rendered in; the DNG gets the reference's capture EXIF,
the darkest triple and `BaselineExposure = E_ref + h`; alpha is weighted out by `writeLinearDng`
(transparent pixels black) and the Orientation is TOPLEFT/1, so the upright frames are not rotated
twice; the sidecar holds the default state with `resultExposure`, the reference's base look and NR
off. arraw does not read BaselineExposure, so the Exposure is not applied twice. Non-linear modes
are unchanged (document still only in apply settings there, empty overrides, same spec, same
import path). Threading and lifetimes are sound: `spec.edit` captures `this` and only reads
`plan_` (const, safe if the batch ever runs items in parallel), and the batch is synchronous inside
`handOver`. `RunCancelled` is not a `std::exception`, so the catch in `writeLinearResult` does not
swallow a cancel. All nine tests the plan names are present and check the right quantities
(end-to-end brightness through `develop`, blown pixels neutral in frame and result, reuse of a
result as a frame).

No important findings.

1. **The open shot's document in linear mode is untested (minor).** `handOver` now passes
   `job_.document` to the batch in linear too, and `toolFrame` finds the batch's photo in the plan
   by its path, which for the document is `document->photo.path()` in both places. Nothing
   exercises this: a test with `job.document` holding unsaved edits (an Exposure, a Custom WB and
   noise reduction on the reference) should show the frames balanced for the unsaved WB, the
   unsaved NR applied, and the result's sidecar Exposure `E_unsaved + h`. It also guards the path
   lookup (a document whose path is spelled differently from `job.frames[i]` but equal by
   `pathKey`, which `prepare` and `handOver` accept, still matches because both sides use the
   document's path; a test would keep it that way).

2. **Clamped Exposure versus unclamped BaselineExposure is untested (minor).** When
   `E_ref + h` exceeds the Exposure range, the sidecar gets `plan_.resultExposure` (clamped, with
   the plan's warning) and the DNG gets the unclamped `E_ref + h`. That matches the plan's wording
   ("its sidecar's Exposure is E_ref + h (clamped ...) and its DNG's BaselineExposure is E_ref +
   h"), but it is a deliberate divergence worth one assertion (e.g. `E_ref = 4`, `h = 2`: sidecar
   5, BaselineExposure 6, warning present) and one sentence in `writeLinearResult`'s brief, so
   nobody "fixes" it to `resultExposure` later. Option: use `resultExposure` for both if the user
   prefers the DNG to open the same in other editors as in arraw; ask.

3. **A linear result without its sidecar opens h stops too dark (minor).** If
   `writeResultSidecar` fails, the warning says only "has no sidecar, so no provenance". For a
   linear result the start state is lost too: it opens at Exposure 0 and the default base look,
   `E_ref + h` darker than the reference. Options: (a) add "and opens at its defaults, Exposure
   +X EV lower than the reference" to the warning in linear mode; (b) leave it, since
   BaselineExposure still carries the brightness for other editors.

4. **The result's metadata is the capture group only (question).** ADR 063 §3 says "the
   reference's EXIF except the exposure triple"; the code carries `capture = true, location =
   false, descriptive = false`, so the merged DNG loses the reference's GPS (and its descriptive
   XMP). For frames that is the plan's rule; for the result a photographer probably expects the
   location to survive a panorama. Options: (a) keep capture only (documented); (b) add
   `location = true` for the result; (c) location and descriptive, with `useSidecar = true`.
   Ask the user; not a bug against the plan's text.

5. **No test with an oriented reference (minor).** Frames are rendered upright and the DNG is
   written TOPLEFT with EXIF Orientation 1, which is right, but nothing guards it: a reference
   with Orientation 6 should give a result whose `readImageMetadata(...).orientation` is the
   identity and whose size is the upright one.

6. **Nits.**
   - Test includes: `#include <tiffio.h>` sits in the public-arraw group (after
     `<WhiteBalance.h>`); CLAUDE.md puts other third-party headers in their own group with Catch2
     and exiv2. clang-format sorts within a group, so it will not move it.
   - Progress in linear mode reports `Importing` at fraction 0.0 twice (once with the output's
     name in `writeLinearResult`, once with the placed name). Monotonic, so harmless; a fraction
     such as 0.5 for the second, or dropping the first, reads better.
   - The `ExportItem` initialiser now spells every field (`.pixels = std::nullopt, .companions =
     {}`) only to reach `captureOverrides`; fine if it silences
     `-Wmissing-field-initializers`, otherwise build the item and set the field after.
   - `initialLinearState` has `@param` but no `@return`, unlike its neighbours.
   - Memory: the whole output is read as RGBA float and the DNG is built in a `QByteArray`, about
     22 bytes per pixel at the peak (a 200 MP panorama: about 4.4 GB). Inherent to D1/L3's
     interfaces, not to this step; worth a line in ADR 063's consequences beside the 12 bytes per
     pixel of the working folder.
   - Size: about 130 lines of code and 400 of tests; within the plan's "about 400".

Verdict: ready to commit. 1 and 2 are small test additions worth doing now; 3 and 5 are optional;
4 is a question for the user.

## B8 — CLI: tool list | show | run (round 1)

Scope: `src/cli/ToolCommand.{h,cpp}` (new), `Command.cpp`, `CMakeLists.txt`, `tests/test_Cli.cpp`,
`tests/CMakeLists.txt`, plus files outside the step's list: `include/Diagnostics.h`,
`src/core/Diagnostics.cpp`, `src/app/DebugLog.cpp`, `src/cli/StreamDiagnostics.cpp`,
`src/core/ExternalToolsJson.{h,cpp}`. The exit codes, the option set, the order of the checks
(the tools file is read and the arguments are checked before any platform loads), the lifetime of
`found` (it points into `catalog`, which outlives it) and the synchronous progress callback are
correct. No correctness bug found. About 420 + 32 lines of code and 230 of tests; within "about 500".

1. **A catch-all public notice, `Notice::ExternalToolRunNote`, carrying free text (design; outside
   the step's files).** Every other notice is one specific event with structured values (ADR 006).
   This one carries progress, each preflight problem, the run's failure, the log's path, the kept
   working folder and the result's warnings, all as one sentence, so a `--log-format json` reader
   cannot tell "the log is …" from "step 2" except by parsing English. `list` also puts a tool's
   *name* in `subject`, which is a file path: the JSON line says `"file": "Fake merge"`.
   Options: (a) a few specific notices, e.g. `ExternalToolProgress` (Info: phase, index, count,
   label), `ExternalToolFrameRejected` (Error, subject = frame, detail), `ExternalToolFailed`
   (Error: reason, then log path and working folder as values), `ExternalToolWarning`,
   `ExternalToolProgramsMissing` (tool, programs; no subject); (b) keep one notice but make its
   first value a stable kind token; (c) keep it for this step and record the debt for B9/B10,
   which need the same events. I lean to (a); a user decision, since it touches the public header.

2. **Promised behaviour without a test.** Nothing tests (a) `--keep-workdir`: the folder remains
   after a success and its path is reported; (b) `FramePlan::warnings` and the result's warnings
   coming out as notices (the plan names this explicitly; the warning loop in `runTool` is never
   run in the suite); (c) a linear-mode run through the CLI (result `.dng`, application kind not
   Core). A fake tool accepting `linear` over two copies of `linear-32x24-neutral.dng`, one with
   a sidecar giving a different Exposure or none of the capture metadata a warning needs, would
   cover (b) and (c) in one case.

3. **The preflight test can pass without the problem lines.** It asserts that stderr contains
   `b.dng`, but opening `b.dng` with an unreadable `b.xmp` already logs a sidecar notice naming it,
   whether or not `runTool` prints `result.problems`. Assert the problem's detail text (or, with
   `--log-format json`, an error-severity line with `"file"` ending in `b.dng`). The final check,
   that `a-merged.tif` does not exist, depends on the extension; check that no `a-merged*` exists.

4. **The duplicate and `--reference` checks reimplement core's path comparison.** `sameFile`
   (`equivalent`, else `lexically_normal`) differs from core's `pathKey`/`sameFileIn`
   (`weakly_canonical`), which the CLI target can already include (`"PathKeys.h"`, private
   `src/core`). Example: a missing `a.dng` and `/abs/dir/a.dng` pass the CLI's check and then make
   `runExternalTool` throw after the platform has started (still exit 2, but by the fallback). Use
   `sameFileIn`/`pathKey` for both checks and drop `sameFile`.

5. **Progress lines say too little.** Each Info line is only `progress.label`: a frame's file name
   or a step's program (`/usr/bin/enfuse`), with no phase or position. Suggest "handing over 2/5:
   b.dng", "step 3/4: enfuse", "importing". `export` and `info` have `--quiet`; `tool run` does
   not, so the progress cannot be silenced short of discarding stderr (optional).

6. **Device options are silently ignored in original mode** (nit). `--device gpu --mode original`
   parses, starts Qt Core and uses no device. `Notice::OptionIgnored` exists for this.

7. **`externalToolToJson` has no unit test of its own** (nit). The CLI round trip compares steps,
   modes and suffix only; compare name, kind and default mode too (or the whole tool), and add a
   case in `tests/test_ExternalToolsJson.cpp` next to `toolEntry`.

8. **`list` details untested** (nit): the shadowed marker and the stderr report of unusable entries
   of the file, both implemented and documented in the header.

9. **Help text** (nit): the string split around `ignore-settings\n` produces one ~95-column line
   among 80-column ones in `tool --help`.

10. **Small inconsistencies** (nit): `show` starts a Core application only to print text it has
    already got; `list` starts before reading while `show`/`run` read first. Harmless; either
    start after reading everywhere or say why `show` needs it.

Style: includes, groups and quoting follow CLAUDE.md; helpers have verb-form briefs, `RunRequest`
and the new notice noun-form; everything is in `arraw`/`arraw::cli`.

Verdict: ready to commit after 2 and 3 (test additions) and 4 (small); 1 is a question for the
user, best settled before B9 reuses the run's reporting; 5 to 10 optional.

## B8 — CLI: tool list | show | run (round 2)

Scope: the uncommitted diff (`src/cli/ToolCommand.{h,cpp}`, `Command.cpp`, `CMakeLists.txt`,
`tests/test_Cli.cpp`, `tests/CMakeLists.txt`) plus the files outside the step's list:
`include/Diagnostics.h`, `src/core/Diagnostics.cpp`, `src/app/DebugLog.cpp`,
`src/cli/StreamDiagnostics.cpp`, `src/core/ExternalToolsJson.{h,cpp}`.

Round 1 status: 1 done with option (a) (six specific notices); 2 done (`--keep-workdir`, warnings
and a linear run through the CLI are tested); 3 done (JSON `external_tool_frame_rejected`, no
`a-merged*`); 4 done (`sameFileIn`/`pathKey`); 5 done for the text, no `--quiet` (it was optional);
7 covered by the CLI round trip comparing every field; 6, 8, 9 open (below); 10 now only `list`
starts before reading, harmless. New since round 1: Ctrl+C turns into a cancel (plan, open item 2
of the B5 review). No correctness bug found in the exit codes, the order of the checks (the tools
file and the arguments before any platform), the lifetime of `found` (points into `catalog`, which
outlives it) or the mode used to pick the application kind.

1. **The interrupt handling has a formal data race and a thread it does not need (medium,
   simplification).** `interrupted` is a `volatile std::sig_atomic_t` written by the handler and
   read by the watcher `jthread`. `volatile sig_atomic_t` is only safe between a handler and the
   thread it interrupted; here the handler may run on any thread (POSIX delivers a process signal
   to any thread that does not block it, e.g. the watcher or a QProcess helper; the Windows CRT
   runs it on a thread of its own), so the cross-thread read is a data race under the C++ memory
   model. `ProgressChannel::cancel()` is a relaxed store to a lock-free `std::atomic<bool>`, which
   is signal-safe ([support.signal]). Options: (a) a `std::atomic<ProgressChannel*>` set by
   `InterruptCancel` and cleared in its destructor, the handler calling `->cancel()` directly: no
   thread, no 20 ms polling, no `<thread>`/`<chrono>`; (b) keep the watcher but make the flag a
   `std::atomic<bool>` (static_assert `is_always_lock_free`). I lean to (a). Note `<atomic>` is
   included today but not used.

2. **The Ctrl+C test passes even if the step is not stopped, and depends on timing (medium,
   test).** The run checks `checkCancelled()` before each step, so if `runToolStep` ignored the
   cancel, the 30 s sleep would end, step 2 would be refused, and the result would still say
   `cancelled`: the test only gets slower. Assert an elapsed bound (e.g. under 10 s). Separately,
   the signal is raised after a fixed 1.5 s; if the run has not installed its handler by then
   (loaded CI, sanitizers), `SIG_IGN` swallows it and the test fails after 30 s. Raise in a loop
   until the run returns, or wait for a marker the fake tool writes when it starts.

3. **A second Ctrl+C does nothing on POSIX, and the platforms differ (low).** glibc's
   `std::signal` keeps the handler installed, so while a hand-over render or the 2 s
   terminate-then-kill is in progress a second Ctrl+C is ignored; the Windows CRT resets SIGINT to
   `SIG_DFL` before calling the handler, so there the second one kills arraw at once (leaving the
   step running and the working folder behind). Options: (a) restore the previous disposition on
   the first interrupt on every platform (`sigaction` with `SA_RESETHAND` on POSIX), accepting the
   orphaned step on a forced quit; (b) keep the handler and document that one Ctrl+C is a cancel
   that finishes within seconds. Also, restoring with `std::signal` drops the previous handler's
   `sigaction` flags (Catch2's handler uses an alternate stack); `sigaction` save/restore keeps
   them. Decide before B9, which needs the same story for the app's destruction.

4. **A failed step is reported with its paths twice, and as prose (low).** `result.error` from
   core already holds "step N (program) failed: …", the log tail, and "The working folder … is
   kept; the log is …". The CLI then records it with the log as subject and adds
   `ExternalToolWorkdirKept`, so the text log names the log and the folder twice, and the JSON
   `external_tool_failed` value is a multi-line sentence with the tail and the paths inside it,
   which round 1's split into structured notices meant to avoid. Options: (a) core keeps the
   paths and the tail out of `error` (they are `log`, `workdir` and a tail field); (b) the CLI
   leaves it as is and the review records it for B10, whose dialog shows the same text.

5. **Device options are still silently ignored in original mode** (round 1 nit 6). `--device gpu
   --mode original` starts Core and uses no device; `Notice::OptionIgnored` exists and `export`
   uses it.

6. **The six new public notices are not in the plan** (docs). B2 recorded
   `ExternalToolsUnreadable` in the plan; B8's file list in `external-tools-hook-plan.md` names
   none of `include/Diagnostics.h`, `src/core/Diagnostics.cpp`, `DebugLog.cpp`,
   `StreamDiagnostics.cpp`, `ExternalToolsJson.{h,cpp}`. Round 1 called option (a) a user
   decision since it touches the public header; record it (plan's answered questions or the
   review resolution), so B9/B10 reuse the notices rather than add more.

7. **Nits.** `list`'s shadowed marker and its report of unusable entries are still untested
   (round 1 nit 8). One help line is 87 columns ("each shot's own settings) and linear
   (camera-space frames; the result is a linear DNG).") among ~82-column ones (round 1 nit 9).
   `externalToolToJson` is documented to throw but is called outside any `try` in `show`;
   unreachable today (only valid tools are found), worth a comment.

Style: includes, groups and quoting follow CLAUDE.md (apart from the unused `<atomic>`); briefs are
verb forms for functions, noun forms for `RunRequest`, `InterruptCancel` and the notices;
everything is in `arraw`/`arraw::cli`. Size about 510 lines of code and 330 of tests, within the
step's estimate.

Verdict: ready to commit after 1 (small) and 2 (test); 3 and 6 are decisions to record before
B9; 4, 5 and 7 optional.

## B8 — CLI: tool list | show | run (round 3)

Scope: the uncommitted diff (`src/cli/ToolCommand.{h,cpp}`, `Command.cpp`, `CMakeLists.txt`,
`tests/test_Cli.cpp`, `tests/CMakeLists.txt`, `include/Diagnostics.h`, `src/core/Diagnostics.cpp`,
`src/app/DebugLog.cpp`, `src/cli/StreamDiagnostics.cpp`, `src/core/ExternalToolsJson.{h,cpp}`,
the plan note).

Round 2 status: 1 done (`std::atomic<ProgressChannel*>`, the handler calls the lock-free
`cancel()` directly; no thread, `static_assert`s on lock-freedom); 2 done (raised in a loop under
`SIG_IGN`, elapsed bound of 10 s, restored disposition checked); 3 deferred and recorded ("B9:
Decided here: the behaviour of a second Ctrl+C"); 6 done (plan note on the six notices); 4, 5 and
7 still open (below). Checked again with no problem found: exit codes and the order of the checks
(tools file, mode, input count, duplicates, reference, programs, all before any platform starts;
the `ExpectExit` test proves it for an unknown tool), the lifetime of `found` (into `catalog`) and
of the channel (outlives `InterruptCancel`; the handler is restored before the target is cleared),
the `std::invalid_argument` catch in `runTool` (only `runExternalTool`'s own entry checks can reach
it: `ToolRun::run` catches every exception from the stages, so an internal `invalid_argument` cannot
turn into exit 2), and the application kind (Core for original, otherwise by the device options).
About 500 lines of code, 330 of tests: within the estimate. No important findings.

1. **The Ctrl+C test does not show that the step had started (low, test).** The interrupter raises
   from 100 ms on. If the cancel lands during the hand-over (slow CI, sanitizers), the run stops at
   `checkCancelled()` before step 1 and the test passes without exercising `runToolStep`'s cancel:
   the comment "The 30 s step was stopped, not merely skipped" holds only when the timing is
   favourable. It never fails falsely, but it can pass vacuously. Options: (a) assert
   `ContainsSubstring("step 1 of 2")` in `err` (cheap, still racy between the report and the spawn);
   (b) have the fake tool's `sleep` write a marker file first and start raising only once it
   exists (exact). I lean to (b).

2. **On Windows, Ctrl+C also reaches the step itself (low, platform).** POSIX steps lead their own
   process group (`ToolProcess.cpp`, `setpgid(0, 0)`); on Windows nothing sets
   `CREATE_NEW_PROCESS_GROUP`, so the console delivers CTRL_C_EVENT to the tool too. The run then
   races between "step N failed" (the tool exited with STATUS_CONTROL_C_EXIT) and "cancelled", and
   may exit 1 with a failure message and a kept working folder instead of a cancel. The test is
   `#ifndef _WIN32`, so nothing notices. Options: (a) set `CREATE_NEW_PROCESS_GROUP` via
   `QProcess::setCreateProcessArgumentsModifier` (with the Job object of the B5 open item 1);
   (b) record it as a Windows open item next to that one.

3. **A SIGINT that was ignored is taken over (low).** `InterruptCancel` installs its handler even
   when the inherited disposition is `SIG_IGN`. A non-interactive shell ignores SIGINT for
   background jobs (`arraw-cli tool run … &` in a script) precisely so that Ctrl+C on the script
   does not reach them; arraw would cancel the run anyway. Conventional fix: if `std::signal`
   returns `SIG_IGN`, put it back and do not listen. (The test's own `SIG_IGN` prelude would then
   need a no-op handler instead.)

4. **A failed step still names the log and the folder twice, in prose (low; round 2 item 4).**
   `result.error` from core holds "step N (program) failed: …", the log tail and "The working
   folder … is kept; the log is …"; the CLI records it with the log as subject and then adds
   `ExternalToolWorkdirKept`. The JSON `external_tool_failed` message is multi-line with the paths
   inside. Either move the tail and paths out of `error` in core (B7a) or accept and leave it to
   B10, whose dialog shows the same text. Decide before B9/B10 reuse the notices.

5. **Device options are still silently ignored where they do nothing (nit; round 1 nit 6, round 2
   item 5).** `--device gpu --mode original` starts Core and uses no device; `tool list --device
   gpu` and `tool show … --gpu-adapter …` are accepted without a word. `export` uses
   `Notice::OptionIgnored` for the same case. `--mode`/`--reference`/`--keep-workdir` outside
   `run` are refused, so the device options are the odd ones out.

6. **Smaller test gaps (nit).** Still untested: `list`'s shadowed marker and its stderr report of
   unusable entries (round 1 nit 8); `show` of an unusable entry and of a tool in an unreadable
   file (two distinct messages in `findTool`); `--mode` given to `list`/`show`; an unreadable
   folder among the inputs exiting 1. In the preflight test, the last assertion checks
   `result.err` for `b.xmp` after the JSON block; it reads like a slip for `json.err` (harmless,
   but move it up beside the text-mode checks).

7. **Small text points (nit).** `externalToolToJson` is documented to throw but is called outside
   a `try` in `show` (unreachable for a found tool; a one-line comment would say so; round 2
   nit). The help and the header do not say that Ctrl+C cancels the run and exits 1, which is now
   promised behaviour. An `ExternalToolFrameRejected` line reads "…/b.dng: b.dng …" because the
   detail already names the frame and `withoutSubject` only strips a full-path prefix (cosmetic).
   `extern "C" onInterrupt` is fine; `<RenderDevice.h>` looks unused in `ToolCommand.cpp` (check
   with the compiler before removing).

Style: includes, groups and quoting follow CLAUDE.md; briefs are verb forms for functions and noun
forms for `RunRequest`, `InterruptCancel`, `interruptTarget` and the notices; everything is in
`arraw`/`arraw::cli`. No over-engineering: the interrupt handling is now the minimum (one atomic
pointer, an RAII guard).

Verdict: ready to commit. 1 is a small test improvement worth doing now; 2 and 3 are short and
should at least be recorded as open items; 4 and 5 are decisions for B9/B10; 6 and 7 optional.

## B9 — App: the run on a worker (round 1)

Scope: the uncommitted diff (`src/app/ExternalToolQueue.{h,cpp}` new, `tests/test_ExternalToolQueue.cpp`
new, `CMakeLists.txt`, `tests/CMakeLists.txt`, the B9 note in `docs/ideas/external-tools-hook-plan.md`).

Checked and found correct: the lifetime of the per-run `ProgressChannel` (`running_` is cleared
under the lock before the channel goes out of scope; the `stop_callback` is declared after the
channel and so destroyed before it, and its destructor waits for a callback in flight); the
window between publishing `running_` and registering the `stop_callback` (a stop requested in
between fires the callback at once in its constructor); `cancel` racing the end of a run (returns
true and the run reports its real result, as documented); callbacks always called outside
`mutex_`, so `onResult`/`onProgress` may call `enqueue`/`cancel`; report order (running run, then
the runs dropped while it ran, then the next queued run); nothing escapes the thread
(`runExternalTool`'s entry `invalid_argument`s and anything else are turned into `error`); the
queue's policy and factory replace the job's (tested both ways); the frame mode is passed through
untouched, so linear runs need nothing here. Matches `ExportQueue`'s shape (one `jthread`,
`condition_variable_any` with the stop token, `dropped_` list) without inventing new machinery.
Includes, groups, quoting, Doxygen briefs (noun forms for the class, aliases and fields, verb forms
for methods) and the `arraw::app` namespace follow CLAUDE.md. About 310 lines of code plus 330 of
tests: within the estimate. No important findings.

1. **Two documented promises are untested (low, test).** (a) "Those cancel dropped before still
   do [report]" on destruction: the destroy test never cancels a waiting run before `reset()`, so
   the `reportDropped()` in the stop branch of `run` is not exercised. Add: enqueue sleeper + two
   waiting runs, `cancel` one waiting, destroy; expect exactly that one id reported as cancelled.
   (b) A throwing `onResult`/`onProgress` does not end the worker: one run with throwing callbacks
   followed by one whose result is collected would show it. Both are a few lines each.

2. **Destruction can block the interface thread for a whole frame render (low, design).** The
   hand-over is cancelled only between files (`runExportBatch` checks the channel per item), so
   closing the window during a full-resolution CPU render of a large RAW waits for that frame
   (seconds), then up to 2 s for a deaf tool. That is what the plan note proposes ("the frame being
   handed over, then terminate and kill after 2 s"), so not a bug; B10 should either show a
   "Stopping the tool…" state before destroying the queue, or `cancel` the running id when the
   close is requested so the wait has already started. Worth one sentence in the B10 notes.

3. **A run that finished as the destructor started is not reported, though its result was placed
   (nit).** `if (!stop.stop_requested()) report(...)` drops a completed success too, leaving a
   `-merged` file and its sidecar beside the source that the app never learned of. Harmless at app
   exit (the next folder scan shows it) and consistent with the header ("a run the destructor cuts
   off ... does not"), but the header could say "including one that had just succeeded".

4. **The callbacks must not destroy the queue (nit, doc).** Destroying the queue from `onResult`
   or `onProgress` (both on the worker) would `join` the worker from itself and throw
   `std::system_error` from a destructor, i.e. terminate. Unlikely with Qt marshalling, but the
   constructor's `@param` notes could say "must not destroy the queue", as they say "must not throw".

5. **The queue records none of B8's run notices (nit, scope).** `log_` reaches only the frames'
   diagnostics; `ExternalToolFailed`, `ExternalToolWarning`, `ExternalToolWorkdirKept` are left to
   whoever receives the result (B10). Fine, and it keeps the queue thin, but B8 round 3 item 4 (the
   failed step naming the log and the folder twice in `error`) is still to be decided before B10
   shows that text.

6. **Plan note wording (nit).** "On POSIX a second one is ignored": with `std::signal` the handler
   stays installed on glibc and macOS (BSD semantics), but POSIX leaves `signal()`'s reset
   behaviour implementation-defined; strictly it is "on Linux and macOS". A second SIGINT just
   cancels the already cancelled channel, so "has no further effect" is the more exact phrase. The
   note is marked as a proposal the user may overrule; that is correct per the plan.

7. **Small test points (nit).** The refused-run test does not check that nothing was written
   (`emptyFolder(root)` and no `a-merged*.tif` before the second run), which is what the comment
   claims. `emptyFolder` is a one-line wrapper of `fs::is_empty`; and `const auto queue =
   std::make_unique<...>` in the first test could be a plain local, as in the others.

Verdict: ready to commit. 1 is worth doing now (cheap, covers the two code paths no test reaches);
2 goes into the B10 notes; the rest optional.

## B9 — App: the run on a worker (round 2)

Scope: the same uncommitted diff after round 1's fixes (`src/app/ExternalToolQueue.{h,cpp}`,
`tests/test_ExternalToolQueue.cpp`, `CMakeLists.txt`, `tests/CMakeLists.txt`, the B9 and B10
notes in `docs/ideas/external-tools-hook-plan.md`).

Round 1 follow-up: 1 (two tests added: "Runs cancelled before the queue is destroyed still report",
"A callback that throws does not stop the queue"), 2 (B10 note), 3 and 4 (header), 6 (plan
wording) and the `namesIn` part of 7 are done. Checked again and still correct: the channel and
`stop_callback` lifetimes, a stop between publishing `running_` and registering the callback,
`cancel` racing the end of a run, callbacks always outside `mutex_`, the report order, nothing
escaping the thread, the queue's policy and factory replacing the job's. Checked as well: the
hand-over's `Renderer` uses `currentDeviceEnvironment()` and the process lens database (what the
app's `ExportQueue` uses by default), so leaving out `ExportQueue`'s environment and lens-database
parameters changes nothing the app does; a cancel during import never removes a placed result
(`importResult` checks only before placing); the frame mode, linear included, is passed through
untouched, as B9 promised. ADR 063 ("The same applies when the owner of a worker is destroyed")
is met: destruction cancels, then waits for the step's end and the working folder's clean-up.
Includes, groups, quoting, Doxygen briefs and `arraw::app` follow CLAUDE.md. No important findings.

1. **The B10 note asks for something a blocking destructor can't do (low, plan).** The new
   B10 line says "Closing the window cancels the running run first and shows a 'stopping' state:
   `ExternalToolQueue`'s destructor may wait for a frame render plus up to 2 s". If the window
   just destroys the queue in its destructor or `closeEvent`, the interface thread blocks in
   `join()`, so no "stopping" state ever paints. The hand-over is cancelled only between files
   (`ExportBatch.cpp`: "the batch is cancelled between files"), so the wait can be a full CPU
   render of a large RAW. Options for B10: (a) in `closeEvent`, when a run is active, `cancel(id)`,
   ignore the event, show "Stopping…", and close again when the cancelled result arrives, after
   which the destructor returns at once (recommended); (b) accept a frozen window for a few
   seconds and drop the "stopping" state from the note; (c) later, have `runExportBatch` hand its
   channel to the frame's render so a cancel lands between rows (a core change, outside B9).
   Rewording the note now saves B10 from going down the wrong road.

2. **"Ends within seconds" in the Ctrl+C proposal is optimistic, and it leaves out the escape
   hatch (low, plan).** With the handler kept installed, a second Ctrl+C on Linux and macOS does
   nothing, and the first one waits for the frame being handed over (same reason as 1). That can
   be well over a few seconds for a large RAW on the CPU, or a decode from a slow network share.
   The proposal is marked as the implementer's and up to the user, which is right. It should
   still say "after the frame being handed over" and name the way out (Ctrl+\ / SIGQUIT, or
   `kill`). The alternative for the user to weigh: the handler sets SIG_DFL after the first
   interrupt, so a second Ctrl+C ends arraw at once. That orphans the step's process group,
   which is why (b) was proposed.

3. **The stop branch's `reportDropped()` is still not exercised (nit, test).** The new test
   "Runs cancelled before the queue is destroyed still report" passes through the top-of-loop
   `reportDropped()`: the cut-off run returns, its report is skipped, and the loop's first line
   reports the dropped run. The call in the `stop.stop_requested()` branch is reached only if a
   `cancel` drops a run between that line and the wait, a window too narrow to test. The code
   there is correct and cheap, and the promise in the header is covered, so leave it. Maybe add
   a comment that it covers only that race.

4. **A run that fails while the destructor waits keeps its working folder and reports nothing
   (nit, doc).** The header covers a run that had "just finished". A step that fails while
   destruction is under way (it crashes as it gets SIGTERM, for example) is a failure, so
   `finish()` keeps the working folder, and the app never hears of it. That's harmless at exit
   (the temporary folder), but the header could say "whatever its outcome".

5. **Callbacks must not wait on the thread that destroys the queue (nit, doc for B10).** The
   destructor joins the worker. A callback that blocks on the interface thread, such as a
   `Qt::BlockingQueuedConnection` or a wait for a reply, deadlocks when the interface thread is
   the one destroying the queue. The constructor's `@param` notes say "must not destroy the
   queue". "Must not wait for the thread that destroys it" belongs beside that, and B10 should
   marshal with a plain queued `invokeMethod` whose context is the window. Posted calls are then
   dropped once the window is gone.

6. **Small code and test points (nit).**
   - In `run`'s `catch` blocks, `result = {};` does nothing: `result` is still
     default-constructed when `runExternalTool` throws.
   - `Pending::id` and `Pending::job` have no `///` briefs, though every other field does.
   - In "A callback that throws does not stop the queue", `CHECK(queue == nullptr)` after
     `queue.reset()` is always true. The second run's result already proves the worker lived on,
     and the join is proved by `reset()` returning, so drop the check or the comment's claim.
   - In the tests, `Collector::results()`/`steps()` and `Step`'s fields have no briefs, unlike
     the rest of the file.

Verdict: ready to commit. Fix 1 (B10 note wording) and 2 (proposal wording) now, since both are
one-line plan edits that steer B10 and the user's decision. The rest is optional.

## B10 — App: Merge menu and the run dialog (round 1)

Scope: uncommitted changes in `src/app/ui/{FilmStrip,MainWindow,StatusLine}.{h,cpp}`, the new
`src/app/ui/ExternalToolRunDialog.{h,cpp}` and `tests/test_MainWindowExternalTools.cpp`, checked
against plan step B10, the Risks and the review resolutions, and ADR 063.

Checked and fine: worker callbacks reach the window only through queued `invokeMethod` with
`this` as context. `externalToolQueue_` is declared after `runningSettings_` and everything it
reports to, and before `photoLoader_`. A cancelled run that was waiting still reports, so
`externalToolRuns_` does not leak entries. The reference rule (the open shot if selected, else
the first) is right. `job.document` is always set, but `ExternalToolJob` uses it only in apply
settings and linear, as the plan asks. Single-mode tools (every built-in) run without the dialog.
Includes, the `arraw::app` namespace and the Doxygen briefs follow CLAUDE.md. The size is close to
the ~600-line estimate.

### 1. (Medium) Frame notices, above all "panorama frames without lens corrections", are effectively hidden

`finishExternalTool` shows `result.warnings` only on success, as the tooltip of a status
message that lasts 15 s, plus the debug log. A preflight refusal or a failure logs them but
leaves them out of the message box. The Risks section ("Frames without lens corrections") says
"the run dialog and the CLI list frames without lens corrections as a notice; the user turns them
on or accepts it". The built-in panorama accepts linear only, so it never opens the dialog, and
the user learns about the seams only after a long run, if at all.
Options: (a) list the warnings in the success message itself, or in a non-modal notice with a
"details" disclosure, and in the refusal and failure boxes too; (b) run `planFrames` before
enqueueing, on the GUI thread or a quick worker pass, and show a confirm step with the notices
when there are any, even for single-mode tools; (c) keep it as it is and change the Risks text to
say "after the run". (a) is the smallest change; (b) is what the Risks describe.

### 2. (Medium) The "stopping" state on close cannot be seen, and merges are cancelled even when the window stays open

`closeEvent` cancels the runs, shows "Stopping the merge…" and calls `repaint()`. Then
`QMainWindow::closeEvent` accepts at once, the window hides, and `~ExternalToolQueue` blocks
later (for a frame render plus up to 2 s) with nothing on screen. The plan asks for a visible
"stopping" state. Also, cancelling comes before the export question. If the user answers
**Wait** there, the window stays open but the merges are already cancelled. That goes against the
function's own rule that running jobs are dealt with "only once the window is certain to go".
Options: (a) do what exports do: ignore the close, set a "close when idle" flag, and call
`close()` from `finishExternalTool` once `externalToolRuns_` is empty (each cancelled run reports
within seconds), with the cancel moved after the export question; (b) keep the current approach
but cancel only on the paths where the close is accepted, and accept that the wait is invisible.
No test covers closing during a run.

### 3. (Low–medium) On success the result is selected, not opened: this departs from the plan

The plan says "On success: `refreshFolder()`, then `setActive(result)`." The code calls
`selectWhenListed(result)` instead and leaves the open photograph alone. The code comment gives
the reason: opening the result at the end of a long run could raise the unsaved-edits question.
plan-steps-2.json says "select the result", and the test name follows it, but the plan wins. The
choice is reasonable. Ask the user, then update the plan's B10 text, or call `setActive` and
accept the question.

### 4. (Low) Debug-log entries do not follow the B8 notice contract

- `ExternalToolFrameRejected` is recorded with no `subject` (the frame) and `values[0]` empty
  instead of the reason token (the CLI writes both, `ToolCommand.cpp:384`). The notice's message is
  `values[1]`, the detail, which is often empty, so the log line can say nothing at all.
- A cancelled run records nothing. The CLI records `ExternalToolFailed` with `cancelled`, and
  `Diagnostics.h` documents that.
- `ExternalToolWorkdirKept` is never recorded. The kept folder appears only in the message box text.
  Fix: share a small helper, or copy the CLI's records (reason token, frame subject, `cancelled`).

### 5. (Low) Tests are missing or weak

- "A failing tool shows the step and offers the log" stores `failedLog` but never checks it
  (non-empty and the file exists). The "offers the log" half is untested.
- Nothing tests that warnings and notices appear (see 1), in the UI or in the debug log.
- "Cancel stops the run…" does not check that the working folder under `w.work` was removed
  (finding 10 of the review resolution).
- Unsaved edits are tested in apply settings against original only. Nothing shows that ignore
  settings leaves them out, or that linear takes them. Linear may need a RAW fixture with capture
  metadata; if so, say so in the test.
- The preflight test does not check the reason text, only the file name.
- Shadowed and unusable entries (disabled, with tooltips) and the film strip's context submenu are
  untested. The strip's submenu shares the filler, so a test can call the filler set through
  `setMergeMenuFiller`, or emit `aboutToShow` on `filmStripMergeMenu`.
- The comment "The file's tools follow, by name" claims an order the test does not check.

### 6. (Low) Status-line text and Cancel go out of step

The merge text is set by `showMessage` with no timeout, so any other status message (an export,
a render error) replaces it until the next progress report, while Cancel stays visible. When one
of several runs ends, "Merged: …" or "Merge failed." replaces the remaining run's status for 8 to
15 s, still with Cancel showing. Also, the plan's example ends the step with "…" ("running cpfind
(2 of 7)…") but the code adds no ellipsis once a step is known. `waitForEnd` in the tests relies on
"…" being absent, which is fragile.
Option: a dedicated label or slot for the merge status beside Cancel, or re-show the merge status
when the transient message expires.

### 7. (Low) Edge cases in `FilmStrip::selectWhenListed`

- If the result is listed but filtered out by the proxy (for example a star filter, since the new
  DNG has no stars), the call refreshes the folder for nothing and `pendingSelect_` lingers until
  the next `listFolder`. The same happens when the user has moved the strip to another folder
  during the run.
- `ClearAndSelect` throws away whatever the user selected during a long run. The current index is
  not moved, so keyboard navigation continues from the old position.
- `model_.rowOf(primary) >= 0 ? proxyIndexOf(primary) : QModelIndex()` repeats the check
  `proxyIndexOf` already makes.

### 8. (Nit) Prompts seam gaps

`runExternalTool` still opens real `QMessageBox`es for missing programs and for exceptions
("Cannot Merge"). A test that reaches either would block. Route them through `refused`, or add a
member to `ExternalToolPrompts`.

### 9. (Nit) Style

- The new code is appended to `MainWindow.cpp` after `} // namespace arraw::app` in a second
  `namespace arraw::app {` block, with its own anonymous namespace at the end of the file. Merge it
  into the existing blocks.
- `reasonOf` and `menuTextOf` use `QObject::tr`, which gives the "QObject" translation context.
  Use `MainWindow::tr`, or `QCoreApplication::translate("MainWindow", …)`.
- The `FilmStrip::setMergeMenuFiller` doc says "Fills the (emptied) menu", but the strip empties
  nothing: the menu is new each time and the filler calls `clear()`. Reword.
- The pending edit is finished before the mode dialog, so cancelling the dialog has already
  committed it. This is harmless, but the doc of `runExternalTool` could say so.

## B10 — App: Merge menu and the run dialog (round 2)

Scope: the same uncommitted changes after the round-1 fixes, checked against plan step B10 (with
its new "Decided here" bullet and the revised Risks text), plan-steps-2.json, ADR 063/064 and
CLAUDE.md.

Resolved since round 1: close now ignores the event, cancels the runs and closes from
`finishExternalTool` once runs and exports are both done, and a test covers it (round-1 #2). Notices
appear in the success box (through the `notices` seam), and in the refusal and failure texts, and
the Risks text now says so (#1). Selecting the result instead of opening it is written into the plan
as a proposed decision (#3). The debug log now matches the CLI: a reason token and a frame subject
for `ExternalToolFrameRejected`, `cancelled` for a cancel, and `ExternalToolWorkdirKept` (#4). The
tests now check the log file, the reason text, the empty working folder after a cancel, and the
notices (#5, in part). The helpers sit in a local anonymous namespace inside the one `arraw::app`
block, which matches the rest of the file. Threading is unchanged and fine: queued `invokeMethod`
with `this` as context, and the queue is declared after everything it reports to. `job.document`
is built as the single-photo export builds it. The core matches it by `pathKey` and uses it only in
apply settings and linear (`openFrame`), as the plan asks.

### 1. (Low–medium) The export "Wait" path never cancels merges, and a merge started while "stopping" holds the close open

- `closeEvent` with exports running: if the user answers **Wait**, the code sets `closeWhenIdle_` and
  returns without calling `cancelExternalTools()`. `finishExport` (and the scope guard in
  `finishExternalTool`) then waits until `externalToolRuns_` is empty as well. A 30-minute panorama
  keeps the window open after the exports end. The status line says nothing about closing, and the
  question named only exports. The plan says "Closing the window cancels the running run first".
- While "stopping", the window still works and Merge is still enabled. A merge started then is not
  cancelled, and when it ends `closeIfWaiting` closes the window: the user did not ask for that
  close after starting new work.
- Options: (a) call `cancelExternalTools()` in the Wait branch too, so that Wait applies to exports
  only. (b) Name the merges in the question ("Exports and merges are running"). (c) While
  `closeWhenIdle_` is set, cancel any newly enqueued run, or disable the Merge actions (in
  `fillMergeMenu` and at the top of `runExternalTool`). (a) plus (c) is the smallest change.

### 2. (Low) The merge status can disappear while Cancel stays visible (round-1 #6, still open)

`showExternalToolStatus` shows a permanent message. `StatusLine`'s timer clears the line when it
expires and does not restore anything. Example: two runs are queued and the first ends, so
"Merged: x" (or "Merge cancelled.") shows for 8 to 15 s, then the line goes blank. The second run's
cpfind step can report no progress for minutes, so Cancel shows with no text beside it. Clicking it
cancels a run the line does not name. The same happens after any timed message from elsewhere (a
render error, "Cannot read the tools file"). Options: (a) a fallback text in `StatusLine` that
`clearMessage` returns to, set by `showExternalToolStatus`. (b) A dedicated merge label beside
Cancel. (c) Call `showExternalToolStatus()` again when the timer fires.

### 3. (Low) Edge cases in `FilmStrip::selectWhenListed` (round-1 #7, still open)

- The result is listed but hidden by the proxy (for example a star filter, since the new file has
  no stars): `takeInsertedRows` calls `selectWhenListed`, which finds no proxy index, so it calls
  `refreshAll()` again for nothing. `pendingSelect_` then stays set until the next `listFolder`.
- `ClearAndSelect` drops whatever the user selected during a long run. The current index does not
  move, so the arrow keys continue from the old position.
- `model_.rowOf(primary) >= 0 ? proxyIndexOf(primary) : QModelIndex()` repeats a check that
  `proxyIndexOf` already makes.
- Option: when `model_.rowOf(primary) >= 0` but the proxy hides the row, drop the request (or
  show a status note) instead of refreshing. Use `setCurrentIndex` with `ClearAndSelect` so that
  keyboard navigation starts from the result.

### 4. (Low) Gaps in the tests

- Unsaved edits are compared only between apply settings and original. plan-steps-2.json asks for
  "apply-settings and linear only". Nothing shows that ignore settings leaves the edits out, or
  that linear takes them. The ignore-settings case costs one more `merge(...)` call in the existing
  test. If linear is impossible with the 32x24 fixtures (no capture EXIF), say so in a comment.
- The film strip's context submenu (`filmStripMergeMenu`, set through `setMergeMenuFiller`) is never
  opened by a test. Neither are the shadowed and unusable entries and their tooltips, or the
  "Unreadable" item.
- The debug-log records fixed for round-1 #4 (reason token, frame subject, `cancelled`,
  `ExternalToolWorkdirKept`) are not checked. `DebugLog` can be read in the test.
- The comment "The file's tools follow, by name" claims an order that no test checks.
- No test covers a second queued run ("(1 more)"), or that Cancel stops the shown (oldest) run and
  not the other one.

### 5. (Low) `tokenOf(FrameProblemReason)` is duplicated

`MainWindow.cpp:4729` copies `ToolCommand.cpp:131`. These tokens form the log contract that B8
defines. A future reason added to one copy and not the other would make the app and the CLI log
different words. Move it into core next to `FrameProblemReason` (`ExternalToolRun.h`), as
`tokenOf(FrameMode)` is in `ExternalTools.h`.

### 6. (Nit) Prompts seam gaps (round-1 #8, still open)

`runExternalTool` still opens real `QMessageBox`es for "needs X, which cannot be found" (programs
gone between filling the menu and choosing the tool) and for exceptions ("Cannot Merge"). A test
that reaches either blocks. Send both through `refused`, or add a member. Also, the missing-programs
path records no `ExternalToolProgramsMissing`, which the CLI does record.

### 7. (Nit) Style and docs

- `reasonOf` and `menuTextOf` still use `QObject::tr`, which gives them the "QObject" translation
  context (round-1 #9). Use `QCoreApplication::translate("MainWindow", …)`.
- `menuTextOf` copies the ampersand escape and the "(unnamed)" fallback of `fillExportPresetMenu`'s
  `add` lambda. A shared helper would keep the two menus the same.
- `std::optional<ExternalToolStore> store;` in `fillMergeMenu` is used in a single statement. A
  plain local inside the `try` is simpler.
- In the plan's B10 text, "On success: `refreshFolder()`, then `setActive(result)`" still stands
  above the new "Decided here" bullet that contradicts it. Change that line to point at the decision.
  The plan's test list also lacks the two new tests ("Closing the window during a merge stops it,
  then closes", "Notices of a run are shown").

## B10 — App: Merge menu and the run dialog (round 3)

Scope: the same uncommitted changes after the round-2 fixes (`src/app/ui/{FilmStrip,MainWindow,
StatusLine}.{h,cpp}`, `src/app/ui/ExternalToolRunDialog.{h,cpp}`,
`tests/test_MainWindowExternalTools.cpp`, the plan's B10 text), checked against plan step B10,
plan-steps-2.json, ADR 063/064 and CLAUDE.md.

Resolved since round 2: the export **Wait** answer now cancels the merges too, and
`runExternalTool` refuses a new merge while the window is closing; the close test covers the
refusal (round-2 #1). The plan's B10 text now points "On success" at the "Decided here" bullet,
describes the Wait behaviour, defers **Manage Tools…** to B10b and lists the two new tests
(round-2 #7, last bullet). Threading is unchanged and still fine: both worker callbacks reach the
window only through queued `invokeMethod` with `this` as context, `externalToolQueue_` is declared
after `runningSettings_`, the status line and the debug log, and before `photoLoader_`. The
catalog `shared_ptr` captured by each menu action keeps the `ExternalTool&` passed to
`runExternalTool` alive across the nested dialog. A single-mode tool leaves `job.mode` empty,
and the core falls back to `tool.defaultMode` (`ExternalToolRun.cpp:913`), which is right.
Includes, the namespace and the Doxygen briefs follow CLAUDE.md. No new correctness bug
found. Every finding below is low severity or a leftover from an earlier round.

### 1. (Low) The merge status can still disappear while Cancel stays visible (round-2 #2, open)

Nothing changed here. With two runs, the first one ending shows "Merged: x" (8 or 15 s) or "Merge
cancelled." (8 s). `StatusLine`'s timer then calls `clearMessage`, and the second run's status
does not come back until its next progress report. A long `cpfind` step sends none, so Cancel sits
beside an empty line and stops a run the line does not name. A timed message from anywhere else
(a render error, "Cannot read the tools file") does the same. Options as before: (a) a fallback
text in `StatusLine` that `clearMessage` returns to, set by `showExternalToolStatus`; (b) a merge
label of its own beside Cancel; (c) call `showExternalToolStatus()` again when the timer fires.
(a) is about ten lines.

### 2. (Low) The run dialog says the wrong thing about original mode and offers a reference that does nothing

- `descriptionOf(FrameMode::Original)` says "The result is a picture, not a RAW." The plan's
  frame-mode table says the result is "what the tool writes, imported as it is". The typical
  original-mode tool (an HDR merge of RAW files such as hdrmerge) writes a raw DNG. Suggest "Each
  shot's file, unchanged; the result is what the tool writes."
- The reference combo is shown and enabled for every mode, but the core reads `job.reference`
  only in linear mode (the plan, the headroom, the encoding and the starting state). `{first}` and
  the result's name both come from `frames.front()`. For a custom tool without linear, the choice
  has no effect. Options: disable or hide the row unless the chosen mode is linear, or say in the
  description that only linear uses it.

### 3. (Low) Edge cases in `FilmStrip::selectWhenListed` (round-1 #7 / round-2 #3, open)

Nothing changed here. The result can be listed but hidden by the proxy (a star or label filter,
since the new file has neither). Then `takeInsertedRows` calls `selectWhenListed`, which calls
`refreshFolder()` a second time for nothing, and `pendingSelect_` stays set until the next
`listFolder`. The same happens when the result's name makes it a companion of an existing shot (for
example `a-merged.dng` beside an earlier `a-merged.tif`): no row is inserted, so the request is never
met. `ClearAndSelect` without `setCurrentIndex` leaves keyboard navigation at the old position.
The `rowOf(primary) >= 0 ? proxyIndexOf(primary) : QModelIndex()` test repeats a check that
`proxyIndexOf` already makes. Option: drop the request when `model_.rowOf(primary) >= 0` but the
proxy hides the row, and use `setCurrentIndex(index, ClearAndSelect)`.

### 4. (Low) Gaps in the tests (round-2 #4, mostly open)

- Unsaved edits: plan-steps-2.json asks for apply settings and linear. The test compares apply
  settings with original only. Nothing shows that ignore settings leaves the edit out (one more
  `merge(FrameMode::IgnoreSettings) == savedIgnore` pair). Nothing shows that linear takes it, or
  says why it cannot (the 32x24 fixtures may lack capture EXIF; if so, write that in a comment).
- The new Wait branch of `closeEvent` (exports running: merges cancelled, the close waits for the
  exports only) has no test. Neither does `finishExport`'s new `externalToolRuns_.empty()`
  condition.
- No test opens the film strip's `filmStripMergeMenu`, or checks the shadowed, unusable and
  "tools file cannot be read" entries and their tooltips.
- The debug-log records (reason token and frame subject for `ExternalToolFrameRejected`,
  `cancelled`, `ExternalToolWorkdirKept`) are not checked.
- No test runs a second queued merge, to show "(1 more)" and that Cancel stops the oldest run
  only.
- The comment "The file's tools follow, by name" still claims an order the test does not check.
- In the reference test, the second `runExternalTool` call reuses `answer = {ApplySettings, 1}`,
  so it runs with `c.dng` as the reference while the comment says "the first is the reference".
  Only the proposed reference is checked, so the test passes. Reset `w.answer` so that the test
  shows what its comment says.

### 5. (Low) `tokenOf(FrameProblemReason)` is still duplicated (round-2 #5, open)

`MainWindow.cpp` (anonymous namespace) and `ToolCommand.cpp:131` hold the same switch. Those
tokens form B8's log contract. Move it into core next to `FrameProblemReason`
(`ExternalToolRun.h`), as `tokenOf(FrameMode)` sits in `ExternalTools.h`.

### 6. (Nit) Prompts seam gaps (round-1 #8 / round-2 #6, open)

`runExternalTool` still opens real `QMessageBox`es for missing programs (programs gone between
filling the menu and choosing the tool) and for exceptions ("Cannot Merge"). A test that reaches
either one blocks. The missing-programs path still records no `ExternalToolProgramsMissing`,
which B8 defines and the CLI records.

### 7. (Nit) Style and docs

- `reasonOf` and `menuTextOf` still use `QObject::tr`, which puts them in the "QObject" translation
  context. Use `QCoreApplication::translate("MainWindow", …)`.
- `std::optional<ExternalToolStore> store;` in `fillMergeMenu` is still used in one statement
  only. A local inside the `try` is enough.
- `menuTextOf` still copies the ampersand escape and the "(unnamed)" fallback of
  `fillExportPresetMenu`.
- In the plan, the edited line "Cancel. On success: `refreshFolder()`, then the result is selected
  (see below). On failure: …" runs past 100 columns. "*(proposed by B10's implementer,
  2026-12-23; the user may overrule)*:" follows "not made active." with a colon after a full
  stop. Rewrap the line and drop one of the two.
- The size is about 860 lines of production code plus 464 lines of tests, against "about 600".
  That is acceptable given the close and notice handling added in rounds 1 and 2.

## B10b — App: the custom-tool dialog (round 1)

Scope: the uncommitted changes (`src/app/ui/ExternalToolsDialog.{h,cpp}` new,
`src/app/ui/MainWindow.cpp` **Manage Tools…**, `tests/test_ExternalToolsDialog.cpp`, the two
CMake lists), checked against plan step B10b, plan-steps-2.json, ADR 063/064 and CLAUDE.md.

What is fine: the dialog writes only through `ExternalToolStore`, so the lock, the Newer and
Unreadable refusals, the built-in protection and the unknown keys of a replaced entry all come
from B3b. Built-ins and shadowed tools are read-only and can be duplicated. A Newer or
Unreadable file makes everything read-only and shows a notice. `validateTool` messages block
Save, and a missing program is listed but does not block Save. The menu action catches
`standard()` throwing, and the dialog is window-modal with `WA_DeleteOnClose`, so there is no
lifetime issue. No threads are involved. Includes, the namespace and the briefs mostly follow
CLAUDE.md. The size (about 550 lines with tests) matches the plan.

### 1. (Medium) Saving under a name that another custom tool already has replaces that tool without asking

`ExternalToolStore::save` replaces whatever entry has the same folded name. That is right for
the store, but the dialog uses it for every Save (`ExternalToolsDialog.cpp:502-516`):
- Add, name it "Foo" while a custom "Foo" exists, then Save: the old "Foo" is overwritten.
  Pressing Add twice and saving "New tool" twice does the same, and so does duplicating "X"
  twice ("X copy").
- Renaming "A" to "B" while "B" exists: `save` overwrites B, then `remove("A")` deletes A, so two
  tools become one. B's steps are lost and nothing says so.

Fix options: (a) before saving, refuse when `catalog_` has a different entry with the same folded
name (`originalName_` empty, or not alike) and say "a tool named B already exists"; (b) ask before
replacing; (c) make Duplicate and Add pick a free name ("X copy 2"). (a) plus (c) is about 20
lines. Add a test: Add plus "Foo" twice keeps one tool and shows the refusal, and renaming onto an
existing name leaves both tools.

### 2. (Medium) A rename loses the entry's unknown keys and its place in the file, and is not atomic

A rename is `save(new)` then `remove(old)`. Because the new name matches no entry,
`toolEntry(clean, nullptr)` makes a fresh entry. So the unknown keys of the renamed tool are
dropped, even though B2 and B3b keep them on every other write. The tool also moves to the end
of the file. The two calls take the lock separately. If `remove` fails (Busy, WriteFailed), both
tools are left in the file, the list is not reloaded, and the error appears under an editor that
no longer matches the file.
Options: (a) add a store operation `rename(old, tool)` (or `save(tool, std::optional<name>
replacing)`) that replaces the old entry in place, keeping its raw JSON, under one lock. That is
the cleanest fix and adds a few lines to B3b's store and its test. (b) Keep two calls, but
`reload()` after a partial failure and name the leftover. Add a test where the file's tool has an
unknown key and is renamed in the dialog.

### 3. (Medium, plausible) Return in a line edit presses **Add** and discards the edits

All the buttons are `QPushButton`s in a `QDialog`, so they are auto-default. When the dialog is
shown, `QDialog::setVisible` makes the first auto-default button after the focus widget in the
focus chain the default. Here the list has focus first, so that button is **Add**
(`toolAddButton`, created right after `list_`). `QLineEdit` does not take Return, so pressing it in
Name, Result suffix or Result extension clicks Add: `startDraft` replaces the edited tool with
"New tool", with no prompt. Not verified by running it; a widget test with
`QTest::keyClick(name, Qt::Key_Return)` after `show()` would confirm it. Fix: call
`setAutoDefault(false)` on Add, Duplicate and Remove, and make Save the default
(`save_->setDefault(true)`).

### 4. (Low) The proposed suffix `-<slug>` is missing, so a new tool starts invalid

The plan says "suffix (proposed `-<slug>`)". A new draft has an empty suffix, which
`validateTool` rejects (`ExternalTools.cpp:315`). Every new tool therefore opens with an error,
and the user has to work out what a suffix should look like. Suggestion: while the suffix is
empty or still the previous proposal, fill it from the name (lower case, runs of
non-`[a-z0-9]` turned into `-`). A duplicate keeps the source's suffix. That is right, but say so
in the code or the plan.

### 5. (Low) Edits are discarded without asking; Remove does not confirm

Selecting another row, Add, Duplicate or Close drops unsaved edits. The class brief says this
("Selecting another tool discards unsaved edits"), but the plan does not decide it. Remove deletes
from the file at once, with no confirmation and no undo. Options: a dirty flag with a
Save/Discard/Cancel question on row change and close (`currentRowChanged` would need to undo the
selection), or at least a confirmation on Remove. A user decision; list it as *(proposed)* in the
plan if it stays as it is.

### 6. (Low) The steps editor cannot hold some arguments, and changes them without saying so

One argument per line, with a blank line between steps. An empty or all-blank argument (for
example `""` passed to a program that wants one) cannot be written, and an argument with a newline
cannot either. Opening and saving a hand-written tool that has one drops it without a word.
Trailing spaces typed after an argument are kept (`stepsOfText` does not trim), so `enblend `
becomes a program that is "not found", and the space is invisible. Options: show a problem when a
line has leading or trailing white space; or note the limit in the placeholder text and in the
docs. A test that a tool with an empty argument either round-trips or is refused would pin down
the behaviour.

### 7. (Low) Stale text in the problems label

`refresh()` returns early for a read-only editor without clearing `problems_`, and `showEntry`
sets it only for unusable, shadowed and built-in entries. When the file is Newer or Unreadable, a
plain custom tool (and a draft from `startDraft`) therefore shows the previous tool's problems
or reasons. Clear `problems_` in `showTool`, or in the early return of `refresh()`.

### 8. (Low) Tests are weaker than the plan's names

- "A new tool is saved and appears in Merge" reads the store and never opens the Merge menu.
  `test_MainWindowExternalTools.cpp` already points the config directory at a temporary one
  (`configDirectoryVariable`). A MainWindow test could save through the dialog, or the store,
  then check that `fillMergeMenu` lists the tool and has `manageToolsAction`. Nothing at all
  tests the new **Manage Tools…** action.
- Not covered: a shadowed tool (read-only, Duplicate enabled, Remove enabled); an unusable entry
  (reason shown, removable); a Newer or Unreadable file (notice shown, Add and Save disabled);
  the default mode and linear depth reaching the store (`toolMode_linear` plus
  `toolDepthCombo` 16 → `linearDepth == 16`, `defaultMode`); the depth combo disabled without
  linear; findings 1 and 2.
- `existingProgram()`'s comment says "the test executable itself", but it returns
  `ARRAW_FAKE_TOOL`.
- The floating `/// The custom-tool dialog, …` at the top of the test file documents nothing.
  Use `//`, or put it on a declaration.

### 9. (Nit) Small code points

- `updateDefaultModes` uses `modes_[3]` to mean Linear. Look the mode up in `allModes`, or name
  the index, so that reordering the array cannot break it.
- `toQString` uses `generic_u16string`, so Windows paths in the Programs line have forward
  slashes. `QDir::toNativeSeparators`, or `u16string()`, shows them as Windows users expect.
- `showTool` enables Duplicate and disables Remove, and `showEntry` then sets both again. One
  place would be clearer.
- Unusable entries are always listed after the usable ones, whatever their order in the file.
  That is fine, but a nameless unusable entry shows as "(unnamed) (unusable)" with Remove
  enabled, and `remove("")` can only fail with NotFound. Disable Remove when the name is empty,
  or say "edit the file to remove it".

## B10b — App: the custom-tool dialog (round 2)

Scope: the same files as round 1, plus the new `ExternalToolStore::save(tool, replacing)`,
`ExternalToolProblem::NameTaken` and their store test, and the *(proposed)* decisions added to
plan step B10b.

Round 1, resolved: 1 (`nameTaken` blocks Save, and `freeName` proposes "X 2" and "X copy 2");
2 (the rename is one `save(tool, replacing)` under one lock and keeps the entry's place and
unknown keys; there are store and dialog tests); 3 (Add, Duplicate and Remove are not
auto-default, Save is the default, and there is a test); 4 (the `-<slug>` suffix follows the name
until the suffix is edited); 5 and 6 (written in the plan as *(proposed)*); 7 (`refresh()` clears
the label); 9 (`linearIndex`, native separators, Remove disabled for a nameless entry). The menu
action, the window-modal `WA_DeleteOnClose` dialog and the Merge menu that is filled on
`aboutToShow` are fine. No threads are involved.

### 1. (Medium) Opening and saving a tool that has an empty or blank argument splits its step in two

The plan's note says an empty argument "cannot be written". The actual effect is worse than
that. `textOfSteps` writes `["prog", "", "x"]` (or `" "`) as `prog\n\nx`, and `stepsOfText` reads
a blank line as a step break. A hand-written tool `[["enfuse", "", "{inputs}"]]` therefore
becomes two steps, `["enfuse"]` and `["{inputs}"]`. Change only its suffix and Save, and the file
now holds a tool that runs `{inputs}` as a program. `validateTool` may or may not catch it,
depending on the arguments. An argument that contains a newline is likewise split into several
arguments. Nothing tells the user. Options: (a) when the tool cannot be shown faithfully
(`stepsOfText(textOfSteps(t.steps)) != t.steps`), show it read-only with "edit the tools file
to change this tool", and keep Duplicate; about 10 lines. (b) Show a problem and block Save
while the text no longer round-trips the loaded steps. Add a test that opens such a tool and
checks that it is not rewritten.

### 2. (Low) After saving a name with outer spaces or in a non-NFC form, the wrong row is selected

`save()` calls `reload(QString::fromStdString(tool.name))` with the name as typed, but the store
writes `normalizedPresetName(name)`: trimmed and NFC. `reload` compares with exact `==`. So for
" Foo " the saved "Foo" is not found and row 0 (a built-in) is selected. That looks as if the
save went somewhere else. Fix: select by `normalizedPresetName(tool.name).value_or(tool.name)`,
or compare with `presetNamesEqual`.

### 3. (Low) Tests still miss the Merge menu, the new action and several states

- "A new tool is saved and appears in Merge" still reads only `store.read()`. No test opens
  the Merge menu or triggers `manageToolsAction`. `test_MainWindowExternalTools.cpp` already
  points the config directory at a temporary one, so a test that saves through the store or the
  dialog and then checks that `fillMergeMenu` lists the tool and has `manageToolsAction` is cheap.
- Still not covered: a shadowed entry (read-only, Duplicate and Remove enabled, Remove deletes the
  file entry and not the built-in); an unusable entry (its reason shown, removable, Duplicate
  disabled); a Newer or Unreadable file (notice shown, editor read-only, Save disabled);
  accepted modes, the default mode, the linear depth and the kind reaching the store; the depth
  combo disabled without linear; a store error during Save (for example the entry removed by
  hand, which gives NotFound) shown in the label.

### 4. (Nit) Small points

- When Save fails (NotFound, Busy, NewerFile), the error is shown but the list is not reloaded,
  so a tool removed outside the dialog stays listed. Reload on NotFound and NewerFile, keeping
  the editor's text, or at least say "reopen the dialog".
- `refresh()` runs `findPrograms` (PATH lookups) on every keystroke. That is fine locally, but it
  can stall on a slow network PATH. A short `QTimer` debounce would avoid that, if it ever
  matters.
- "a tool named X already exists" is built in English outside `tr()`, unlike the other dialog
  text. `validateTool`'s messages are English too, so this is consistent with them, but the
  dialog's own text should use `tr()`.
- Duplicate copies the saved tool, not the edits shown, when a custom tool with unsaved edits is
  selected. That follows the documented "edits are dropped" rule, but it may surprise; consider
  `toolOfEditor()` whenever the editor is editable.
- Briefs are missing on `Entry::tool`, `Entry::unusable`, `editable_` and `loading_`. Close is
  connected to `accept` although it is a RejectRole button; that is harmless.
- Size: 618 lines of production code (header plus source) and 331 lines of tests, against
  "about 550". That is acceptable for what round 1 asked for.

## B10b — App: the custom-tool dialog (round 3)

Scope: the same uncommitted files as round 2 (`src/app/ui/ExternalToolsDialog.{h,cpp}`,
`MainWindow.cpp` **Manage Tools…**, `ExternalToolStore::save(tool, replacing)` with
`ExternalToolProblem::NameTaken`, the store and dialog tests, and the *(proposed)* decisions in
plan step B10b), checked against the plan, plan-steps-2.json, ADR 062/063/064 and CLAUDE.md.

Round 2, resolved: 1 (a tool whose steps do not round-trip is shown read-only with a reason, and
Duplicate is disabled; a test covers an empty argument, a blank one and one with a newline, and
checks that the file is not touched); 2 (the row is selected by the normalized name, and there is
a test). The proposed decisions are written in the plan. `just format-check` is clean. No threads
are involved, and the window-modal `WA_DeleteOnClose` dialog has no lifetime issue.

### 1. (Medium) Remove on a "duplicate name" unusable row deletes the usable tool

When the file has two entries whose names fold alike, the parser keeps the first and marks the
second unusable with "duplicate name" (`ExternalToolsJson.cpp:442`). The dialog lists that second
entry as "X (unusable)" and enables Remove for it. `remove()` then calls
`store_.remove(entries_[row].tool.name)`, and `ExternalToolStore::remove` deletes the *first*
entry whose name folds alike (`findEntry`). That is the good tool. The broken duplicate stays,
and after the reload it is the only "X", still unusable. The same file blocks editing the good X:
`save(tool, "X")` finds the duplicate as a rival and throws NameTaken ("a tool named 'X' already
exists"), while the dialog's `nameTaken` ignores every name that folds like `except`, so Save is
enabled until the click fails. Options: (a) in the dialog, disable Remove for an unusable entry
whose name folds like an earlier entry, and say "edit the file to remove the duplicate" (a few
lines); (b) give the store a way to remove by index or by "the unusable entry named X"
(`remove(name, unusableOnly)`), which B3b's tests would need too; (c) in `save` with
`replacing`, skip unusable duplicates of the replaced name in the rival check. Add a dialog test
with a duplicated name in the file.

### 2. (Low; third round) "A new tool is saved and appears in Merge" still does not look at Merge, and **Manage Tools…** is untested

The test reads only `store.read()`. Nothing opens the Merge menu after a save, and nothing
triggers `manageToolsAction`: `grep` finds no use of `manageToolsAction` or
`ExternalToolsDialog` outside the dialog's own tests. `test_MainWindowExternalTools.cpp` already
points the config directory at a temporary one. One test there could save a tool through the
store, fill the Merge menu, check that the tool and `manageToolsAction` are listed, and trigger the
action to check that an `externalToolsDialog` child opens. Still not covered either: a shadowed
entry (read-only, Remove deletes the file entry and leaves the built-in); an unusable entry (reason
shown, Duplicate disabled); a Newer or Unreadable file (notice, read-only editor, Save disabled);
the accepted modes, default mode, linear depth and kind reaching the store; a store error on Save
shown in the label.

### 3. (Low) With a Newer or Unreadable file, Add and Duplicate stay enabled and open read-only drafts

`startDraft` passes `fileUsable` as `editable`, so the draft cannot be edited or saved, but the
buttons that start one look active, and the list loses its selection. Disable Add and Duplicate
when the file is not usable. Only the notice at the top explains the state.

### 4. (Nit) `stepsLost_` and its problem line can no longer be reached

A lossy entry is never editable, and `refresh()` returns before the `stepsLost_` check for a
read-only editor. Drafts come from Add (no steps), from Duplicate (disabled for a lossy tool), or
from `toolOfEditor()`, whose steps always round-trip. So `stepsLost_`, its assignment in
`showTool` and the extra problem are dead code. Remove them, or keep them with a comment that
they are a safeguard.

### 5. (Nit) Points carried over from round 2

- When Save fails (NotFound, NameTaken, NewerFile, Busy), the error is shown but the list is not
  reloaded, so a tool removed or renamed outside the dialog stays listed.
- The dialog's own problem strings ("a tool named X already exists", "the steps have an empty
  argument…") are built outside `tr()`.
- `Entry::tool`, `Entry::unusable`, `editable_` and `loading_` have no briefs. Close, a RejectRole
  button, is connected to `accept`.
- `refresh()` runs `findPrograms` on every keystroke.
- `ExternalToolProblem::NameTaken` is inserted before `NotUnreadable`, which renumbers that
  enumerator. Nothing switches on it or stores the value (checked with grep), so this is harmless.
- Size: 640 lines of production code (header plus source) and 372 lines of tests, against "about
  550". Acceptable for what rounds 1 and 2 asked for.

## B11 — Real tools, CI and docs (round 1)

Reviewed `git diff HEAD` plus the untracked `tests/support/SyntheticScenes.{h,cpp}` and
`tests/test_ExternalToolsReal.cpp`. I ran `ARRAW_REQUIRE_MERGE_TOOLS=1 arraw-tests "[real]"`
(container-debug): 10 cases, 296 assertions, all pass in about 12 s. The panorama is 1007 by 401;
the focus stack takes 99.2 % to 99.7 % of each band from its sharp frame. The template change
(`--contrast-edge-scale=0.3`) is small, appears identically in the code, the unit test, ADR 063
and both plans, and no other behaviour changes. CI sets the variable and `install-deps.sh`
installs `hugin-tools enblend enfuse`; the `[slow]` ctest discovery runs these tests on CI.
No production-code bugs found. All findings are about test strength and docs.

### Findings, most severe first

1. **The "5 % apart" float check is circular, so it can never fail** (`test_ExternalToolsReal.cpp`,
   section "two values 5 % apart have the linear mean within 1 %"). It picks the pixel whose
   *linear* weight is closest to 0.5, then checks that this pixel's value is within 1 % of the
   linear mean. By construction such a pixel is within `best * 0.02` of 0.41, so once
   `best < 0.1` the check passes whatever the blend space is. The plan wants the midpoint of the
   *mixing* weight. Fixes: (a) pick the pixel by its log(1 + v) weight (the actual mixing
   weight; that is what the other sections establish) and compare its value with the linear
   mean; or (b) use the geometric middle of the seam blended with a three-channel pair, as the
   0.12/0.61 case does. Also, all three channels are equal here, so the channel-agreement idea
   used elsewhere does not apply.
2. **The versions are never logged.** "The tools on PATH accept the options…" puts the version
   line in `INFO(...)` followed by `SUCCEED()`. Catch2 prints INFO only with a failing assertion
   (or `-s`), so a normal CI log has no versions. I checked: with no `-s`, the output has none.
   The plan says "versions logged", and the ADR/plan notes depend on knowing which enblend/enfuse
   CI ran. Fixes: `WARN(program << ": " << header)`, which always prints; or write them with
   `std::cout`/`UNSCOPED_INFO` plus a reporter flag in CI. Also, reading the *second* line of
   the log assumes `runToolStep`'s one-line header. A comment should say so, or the code should
   look for a line containing a digit.
3. **"Frames a stop apart come out matched: no step above 2 % across the seam" is not tested
   as planned.** The Hugin test compares the two flat *ends* (frame 1 alone and frame 3 alone).
   That catches a gain mismatch, but nothing checks for a step across the seams in the overlaps,
   which is what the plan names. Fixes: (a) a separate case (or a section) whose scene is flat
   across an overlap between a normal frame and the dark one. Then check that neighbouring
   columns differ by at most 2 % along a row through the seam. (b) Add the same check to the
   existing case by making the 2-3 overlap flat in the synthetic scene.
4. **The panorama width bound is too loose to show three frames were stitched.**
   `size.width > panoramaFrameWidth + 100` (700) also accepts a stitch that dropped one frame
   (about 800); the real result is 1007. Use something like `> 0.9 * 1000` (scene width), or
   derive it from `panoramaOffsets.back() + panoramaFrameWidth`.
5. **"Linear DNG" is only checked through its extension and values.** The Hugin case checks
   `.dng` and the levels but not that the result is the linear (LinearRaw / `CameraNative`)
   DNG that B7b produces. A one-line check of the encoding (`std::holds_alternative<CameraNative>`
   on the read metadata, or the photometric tag) would pin the "result follows the mode" promise
   in a real run. Similarly, the enblend "keeps float" path checks `bits == 32` but not
   `SAMPLEFORMAT_IEEEFP` (the nona case does both).
6. **The `align_image_stack -l` check is a mean within 1 %.** It is enough to catch a gamma
   or response curve (the mean would move by tens of percent), but it has no control. A
   per-pixel check on a pixel well inside the frame would be stronger and cost nothing. Minor.
7. **ADR 063 says "accepted … the real-tool tests of step B11 passed" before CI has run them.**
   They pass in the container, which installs the same Ubuntu packages, so this is very likely
   true. But the plan's acceptance is "passes on Linux CI". Either word it as "passed in the
   container; required on Linux CI", or flip the status after the first green CI run. The status
   line is also now about 150 characters; wrap it like the rest of the file.
8. **`desired-features.md` says the result is always "a linear DNG".** That is true for the
   built-in presets (linear mode). A custom tool in apply-settings or original mode gives a
   TIFF/other result. Suggest "imports their result (a linear DNG for the built-in merges)".
9. **Style nits (CLAUDE.md):**
   - Briefs on functions should be verb forms: `searchPath` ("Folders of the `PATH`"),
     `sampleAt` ("One channel of a pixel…"), `meanOf` ("Mean of a channel…") are noun forms.
     `sampleTypeOf` has no comment. In `SyntheticScenes.cpp`, `makeFrame` says "Writes a
     frame" but it only builds one in memory.
   - `SyntheticScenes.cpp` includes `"Fixtures.h"`; every other user (and CLAUDE.md's example)
     spells `"support/Fixtures.h"`.
   - `<tiffio.h>` sits in the public-arraw group. clang-format's case-insensitive
     `^<[A-Z]…\.h>$` category puts it there, and `test_ExternalToolRun.cpp` already does the
     same, so this follows existing practice. Fixing it needs `CaseSensitive: true` in
     `.clang-format` (out of scope here; worth a separate change).
   - `ARRAW_REQUIRE_MERGE_TOOLS_OR_SKIP` copies the shape of `ARRAW_REQUIRE_LENSFUN_OR_SKIP`.
     That is fine while there are two; a third gate would argue for one
     `requireOrSkip(envVar, missing)` helper in `tests/support`.
10. **Size:** about 850 new lines (604 test, ~250 scenes) against "about 450". This is test code
    and mostly earns its keep. `support/ImageCompare` works on 8-bit `QImage`s, so it does not
    already provide the float pixel helpers (`sampleAt`, `meanOf`, `checkCovered`). If later tests
    need them, move them to `tests/support`; there is no need now.

### Not findings (checked)

- Writing `FocalLengthIn35mmFilm` with Exiv2 after `exportImage` rather than through
  `CaptureOverrides::focalLength35mm` is justified: the override is written only when the source
  has none, and `exif-32x24.dng` has one. A one-line comment saying so would help the next
  reader.
- The float log(1 + v) behaviour is documented (ADR 063 section 4, hook plan) and tested (the
  0.12/0.61 case: log weights agree within 0.001, 3 % to 9 % below the linear mean), as the user
  decided on 2026-12-20. Not raised as an open question.
- Matching to the darkest frame ("the ends are the dark frame's values") agrees with the
  `writePanoramaFrames` comment and B4's capture-exposure matching.
- ADR 006 note, README commands and the CLI's usage-error behaviour for missing programs match
  `src/cli/ToolCommand.cpp`.
- B11b is correctly declared unnecessary in the hook plan, `external-tools-plan.md` and ADR 063.

### B11 round 2

Applied: the 5 % case now picks the pixel by its log(1 + v) weight; the version case uses `WARN`;
the Hugin test requires a width above 900 px, a linear DNG (photometric 34892), and has the
"Frames a stop apart come out matched: no step above 2 % across the seam" section (the panorama
scene is now flat in a band through its middle rows, and every neighbouring column pair of the
middle row is checked per channel); the focus-stack test checks the linear DNG; the float enblend
case checks `SAMPLEFORMAT_IEEEFP`; ADR 063 status and `desired-features.md` reworded; doc briefs
and the `FocalLengthIn35mmFilm` comment added. Left as asked: the `<tiffio.h>` grouping and the
per-pixel `align_image_stack -l` check. Deviation: `SyntheticScenes.cpp` keeps `"Fixtures.h"`,
because `tests/` is not an include directory, so `"support/Fixtures.h"` does not compile from
there. The `[real]` cases and the full `[tools]` group pass with `ARRAW_REQUIRE_MERGE_TOOLS=1`.

## B11 — Real tools, CI and docs (round 2)

Reviewed `git diff HEAD` plus the untracked `tests/support/SyntheticScenes.{h,cpp}` and
`tests/test_ExternalToolsReal.cpp`, after the round-1 fixes. Rebuilt (container-debug) and ran
`ARRAW_REQUIRE_MERGE_TOOLS=1 arraw-tests "[real]"`: 10 cases, 3252 assertions, all pass. The only
production change is still `--contrast-edge-scale=0.3` in the focus-stack template. It matches
the unit test, ADR 063 and the hook plan. There are no threading or lifetime concerns: the
tests are single-threaded and each uses its own `TempDir`. The round-1 items are applied as the
round-1 resolution says. The float log(1 + v) mixing is documented and tested as the user
decided (2026-12-20), so it is not raised again here.

### Findings, most severe first

1. **Hugin's version is still not logged** (`"The tools on PATH accept the options…"`). The
   `WARN` output in this container is `enblend 4.2` and `enfuse 4.2`, but for `nona`,
   `align_image_stack` and `pto_gen` it is `unrecognized option '--version'`. Hugin's programs
   have no `--version` option. They print `<program> version 2025.0.1…` as the second or third
   line of `--help`, which the test already runs. Because of this the plan's "versions logged"
   is only half met, and CI would not record the Hugin version the ADR's measurements depend on.
   Fixes: (a) for every program, `WARN` the first line of the `--help` output that contains
   `version`, and drop the `--version` loop; (b) keep `--version` for enblend/enfuse and use
   (a) for the Hugin programs.
2. **The "no step above 2 % across the seam" section checks the gradient, not the step.** It
   requires neighbouring columns of the flat middle row to differ by at most 2 % of the
   expected value. enblend spreads a seam over a multi-resolution transition, which is many tens
   of pixels wide in a flat region. A full one-stop mismatch (0.075 against 0.15) spread over
   100 px is about 0.5 % per column, so this section alone would pass it. Today the flat-ends
   check catches a frame-3 mismatch, but nothing would catch a mismatch of the middle frame.
   Fix, simpler and stronger: since the whole middle row is flat by construction, require
   `|value - expected| <= 0.02 * expected` for every column (or check that the row's max minus
   min is at most 2 %). This makes the section a real level check across both overlaps.
3. **The focus-stack "≥ 90 % from the sharp frame" counts the nearest frame, not the source.**
   A pixel counts as "from the sharp frame" when its value is closer to that frame than to the
   other two. That holds whenever the sharp frame's weight is above about one half. A soft
   blend (for example, without `--hard-mask`, or with masks that mix 60/40) would still score
   near 100 %. That is a weaker claim than the plan's "comes at least 90 % from". Fixes:
   (a) also require the value to be within a small tolerance of the sharp frame, for example
   `distance(k) <= 0.25 * others`, which bounds the other frames' weight at about 25 %;
   (b) recover a per-pixel weight against the nearest other frame and require at least 0.9.
   Either one still passes with the 98–99 % measured.
4. **Doxygen briefs (CLAUDE.md): two functions still have noun briefs.** `panoramaLevel` in
   `SyntheticScenes.cpp` ("Level of the panorama scene at a pixel.") should read "Gives the level
   …". `weightsOf` in `test_ExternalToolsReal.cpp` ("Weight of the first frame …") should read
   "Recovers the weight …". Round 1 named a similar set, and these two were missed.
5. **`external-tools-plan.md` line 76–78 still sketches the focus-stack `enfuse` without
   `--contrast-edge-scale=0.3`.** The paragraph calls itself illustrative and defers to the hook
   plan, so this is harmless. But the same file's step 4 now says the option "is in the
   template", so adding it costs nothing. (Round 1 said it appears "in both plans"; it does
   not in this sketch.)
6. **The `5 %` float section is now correct but can hardly fail.** At 0.40/0.42, the
   log(1 + v) midpoint is 0.40996, against a linear mean of 0.41 (0.01 %). The 1 % tolerance
   also accepts any pixel with a weight between about 0.3 and 0.7. This is the plan's
   documenting check ("small differences are nearly linear"), so it is acceptable. A comment
   with the expected 0.40996 would make its purpose clear. Nit.
7. **Nits, unchanged by choice:** `<tiffio.h>` sits in the public-arraw include group (the
   `.clang-format` category, as round 1 explained). `"Fixtures.h"` without `support/` in
   `SyntheticScenes.cpp` is justified because `tests/` is not an include directory. ADR 063's
   status line (121 characters) is still unwrapped, but the file already has longer lines.

### Not findings (checked)

- The test frames are tagged with the fixture camera "Arraw Fixture One / Fixture 35mm F2.8",
  which lensfun does not know. So CI's `-DARRAW_WITH_LENSFUN=ON` cannot add a lens correction
  that the container build (also lensfun ON) lacks, and the geometry and levels are the same on
  both.
- CI: only the Linux job sets `ARRAW_REQUIRE_MERGE_TOOLS`. `tools/ci/install-deps.sh` installs
  the programs. `ctest -j` is safe because each case works in its own temporary folders.
- The 16-bit linearity checks (enblend seam, enfuse weights) use agreement of the per-channel
  linear weights within 0.005. A log or gamma blend fails that, so they are real tests of the
  identity blend space.
- The built-ins are not stored in `external-tools.json` (the store refuses their names and
  takes them from `builtInExternalTools()`). So the template change reaches existing users
  without a migration.

## B11 round 3

Tests and docs only. Version logging now uses `--help` for nona, align_image_stack and pto_gen
(first line containing "version"; all three print nona's version line, enblend/enfuse 4.2). The
seam check also checks the level per channel (worst deviation, 2 %); it passes on the installed
tools. The focus-stack check now counts a pixel as sharp only if it is nearest and within 0.25 of
the distance to the other frames (threshold stays 90 %): bands 0 and 1 pass, band 2 FAILS with
fromSharp 11597 / total 15677 (74 %). Neither the factor nor the threshold was changed; the
decision is open. `[tools]`: 138 cases (137 passed, 1 failed), 1777 assertions (1 failed).

## B11 — Real tools, CI and docs (round 3)

Reviewed `git diff HEAD` plus the untracked `tests/support/SyntheticScenes.{h,cpp}` and
`tests/test_ExternalToolsReal.cpp`, after the round-2 fixes. Ran `arraw-tests "[real]"`
(container-debug, tools installed): 10 cases, 303 assertions, all pass, but in **3 min 44 s**
(round 1: about 12 s). The production change is still only `--contrast-edge-scale=0.3`, and the
unit test, ADR 063 and both plans match it. There are no threading or lifetime concerns. Without
the programs (`PATH=/nonexistent`), ctest reports the `[real]` cases as Skipped, not Failed. The
float log(1 + v) mixing is documented and tested as the user decided, so it is not raised again.

### Findings, most severe first

1. **`runTool` returns the accumulated log of every earlier call, so the option checks and the
   version lines are wrong** (`test_ExternalToolsReal.cpp`, `runTool` and "The tools on PATH
   accept the options…"). `runToolStep` opens the log with `QIODevice::Append`
   (`ToolProcess.cpp:264`), and `runTool` always uses `folder/tool.log`. In one `TempDir`, each
   `help(program)` therefore returns its own help *plus everything before it*. So:
   - The round-3 note says "all three print nona's version line". That is not Hugin's
     behaviour; it is this bug. `align_image_stack --help` prints `align_image_stack version
     2025.0.1…` and `pto_gen --help` prints `pto_gen version …`. The test finds the first
     "version" line in the accumulated text, which is always nona's. The CI log then mislabels
     two of the five versions.
   - The `enfuse` option checks run against a text that also contains `enblend --help`, so
     `--blend-colorspace` would pass for enfuse even if only enblend had it. `align_image_stack`'s
     `-l ` check runs against nona, enblend and enfuse help as well. The checks do not test what
     their names say.
   - In the other tests, the failure `INFO` dumps earlier programs' output too, which is noise
     only.

   Fixes: (a) in `runTool`, `fs::remove(log)` before the call; (b) use a log per call, named
   after the program and a counter; (c) give `runToolStep` a truncate option (production
   change, not needed).
2. **The Hugin test takes about 214 s, because `sampleAt` converts the whole panorama on every
   sample.** `sampleAt` calls `toRgbaF32(image)` whenever the image is not `RgbaF32`. The
   `loadImage(run.result)` of the DNG is not `RgbaF32`, and the round-2 per-column section calls
   `sampleAt` about 9000 times on a 1007 by 401 image (`--durations yes`: 214.2 s in the
   section, 221.7 s for the case). That adds about 3.5 min to every Linux CI run in Debug, and
   more on slower runners. It works within ctest's default 1500 s, but the margin is shrinking.
   Fix: `const ImageBuffer result = toRgbaF32(loadImage(run.result));` as the focus-stack test
   already does. Better still, make `sampleAt` require `RgbaF32` (`REQUIRE(image.format() ==
   PixelFormat::RgbaF32)`) so that the slow path cannot come back. The enblend/nona tests then
   convert once after `readTiff`.
3. **The focus-stack criterion is still effectively "nearest", and the docs' 83 % / 98 % rely
   on it.** A pixel counts when it is nearest to the sharp frame *and* `distance(k) <= 0.5 *
   others`. Take a blend `w·sharp + (1−w)·other` against the nearest other frame: the second
   condition means `w >= 0.5`, which "nearest" already implies. So round-2 finding 3 (bound the
   other frames' weight) is not addressed; only the wording changed. The round-3 note shows why
   it matters: at 0.25 (other frames' weight ≤ 25 %), band 2 scored 74 %. In the bottom band,
   enfuse gives the sharp frame often less than three quarters of the weight. ADR 063, the hook
   plan and `external-tools-plan.md` report "98 % of a band's pixels came from the frame in which
   it is sharp", which overstates this. The figure covers only the *informative* pixels (frames
   differ by ≥ 0.01) and uses a majority-weight test. This is the open decision the round-3 note
   names. Options:
   (a) keep 0.5, drop the redundant clause, and reword the docs as "for 98 % of the pixels that
   tell the frames apart, the sharp frame has the larger weight";
   (b) keep 0.25 and investigate band 2. It is the band nearest the bottom edge. Pyramid edge
   effects and `align_image_stack -m` cropping or resampling are candidates: compare against the
   aligned TIFFs in the kept work folder rather than the source DNGs;
   (c) tighten the synthetic out-of-focus frames (a true blur of the sharp texture rather than
   fewer octaves renormalised by a different weight sum, which also changes the contrast of the
   coarse octaves) and re-measure.
   Whichever you choose, the 83 % comparison in the docs should say which metric it used.
4. **"In flat regions the focus stack equals the common value" checks three pixels.** The plan
   asks about flat regions. The test reads `x = 15` at rows 20, 150 and 280 only. A loop over the
   flat strip away from its edge (`x < focusFlatWidth - 10`, all rows) costs nothing once the
   result is converted (finding 2) and also catches a border or pyramid artefact. Minor.
5. **`searchPath()` duplicates what `findPrograms` already does.** `findPrograms` tries the given
   folders "first, in order, then `PATH`" (`ExternalTools.h:164`), so the test searches `PATH`
   twice. Pass `{}` and delete `searchPath()` together with the four Qt includes it needs.
   Simplification.
6. **`align_image_stack -l` has no control.** The test compares means within 1 %, so it would
   pass just as well without `-l` if the program treated float input as linear anyway. Naming
   the test after `-l` claims more than it shows. Accept as documentation, or rename it to
   "align_image_stack keeps linear float frames linear". Nit (round 1 item 6, left as asked).
7. **Doc nits.** ADR 063's status line was rewrapped into one line of about 120 characters
   followed by a short one. The new `desired-features.md` sentence ends in a line of about 115
   characters. The ADR 063 status says "Linux CI runs them": true of the workflow, but no CI run
   has happened yet (the change is uncommitted). The round-1 suggestion "required on Linux CI"
   is more accurate until the first green run.
8. **Unchanged by choice (not raised again):** `<tiffio.h>` in the public-arraw group (a
   `.clang-format` category limitation); `"Fixtures.h"` in `SyntheticScenes.cpp` (`tests/` is
   not an include directory).

### Not findings (checked)

- The plan's twelve test cases are all present. The two focus-stack cases are merged into one
  `TEST_CASE`, and "frames a stop apart" is a `SECTION` of the Hugin case, which still runs once.
- The panorama level check now covers the whole flat middle row across both overlaps, so it
  catches a gain mismatch of any frame. The per-column step check on its own is weak (round-2
  item 2), but it is harmless.
- Matching to the darker frame (`0.5 * sceneLevel * channelFactor`) agrees with the
  `SyntheticScenes.h` comment. `autooptimiser` runs without `-m`, so the match comes from Arraw's
  capture-exposure matching, not from Hugin's photometric optimisation.
- `missingMergeTools()` covers every program of both built-ins, and `ARRAW_REQUIRE_MERGE_TOOLS=0`
  or an empty value behaves as unset.

## B11 — Real tools, CI and docs (round 1)

(A fresh pass by a new review run, after the three rounds above. It is titled "round 1" as the
workflow asked.) Reviewed `git diff HEAD` plus the untracked `tests/support/SyntheticScenes.{h,cpp}`
and `tests/test_ExternalToolsReal.cpp`. I ran `ARRAW_REQUIRE_MERGE_TOOLS=1 arraw-tests "[real]"
--durations yes` (container-debug): 10 cases pass in about 7 s in all (Hugin 1.8 s, focus stack
1.7 s). With an empty `PATH` all 10 skip (exit 4); with the variable set they fail. The ctest
registration carries `SKIP_RETURN_CODE 4`, so "skips cleanly here" holds. The round-3 items are
fixed: `runTool` removes the log first, `sampleAt` requires `RgbaF32`, `searchPath()` is gone, and
the flat strip is checked over all rows. The only production change is still
`--contrast-edge-scale=0.3`, and the unit test, ADR 063 and both plans match it. There are no
threading or lifetime concerns. The float log(1 + v) mixing is documented and tested as the user
decided (2026-12-20), so it is not raised again.

### Findings, most severe first

1. **The focus-stack criterion moved from "≥ 90 % from the sharp frame" to "≥ 80 % of its
   Laplacian energy", and the plan still states the old one.** The hook plan says "each band of
   the synthetic stack comes at least 90 % from the frame in which it is sharp" ("Real tools on
   linear data", line 312), and B11's test list says "(≥ 90 %)" (line 780). The new "B11 result"
   paragraph says "every case below passes". The test checks `kept >= 0.8 * sharp` on energy,
   and the bottom band is at 85 %. Round 3 saw the bottom band fail (74 %) under a weight-bound
   metric. The metric was then changed, not the template, and fallback (a)
   (`--gray-projector=l-star`), which the plan requires before declaring B11b unnecessary, is not
   reported as tried. The new metric is defensible. Energy goes with the square of the sharp
   frame's weight: a uniform weight w keeps w², and a blurred frame adds almost nothing (0.5 %).
   So "90 % weight" corresponds to about 81 % energy. Options:
   (a) set the threshold to `0.81` (0.9²) with a comment that derives it, and rewrite lines 312
   and 780 of the plan to state the energy criterion;
   (b) keep 0.8 but say in the plan that it was relaxed, and why;
   (c) try `--gray-projector=l-star` on the bottom band and record the result. That is cheap with
   `keepWorkdir`, and it closes the plan's condition for skipping B11b.
2. **The energy metric can be inflated by artefacts.** The top band keeps 103 % of the sharp
   frame's energy. Something other than the sharp frame adds high frequencies, most likely mask
   seams or pyramid ringing of `--hard-mask`. Those same artefacts can hide a partly blurred band,
   because a seam-laden band that is 25 % blurred could still reach 80 %. Options: (a) cap `kept`
   at the sharp energy, or also check that `kept <= 1.1 * sharp`, so that an excess shows up;
   (b) add a correlation check against the sharp frame, i.e. the normalised dot product of the
   two Laplacians at least 0.9. This tells "the sharp frame's detail" apart from "some detail".
   (b) is the stronger fix.
3. **ADR 063 leaves the bottom band's shortfall "not looked into".** This is honest, but it is
   the one measured weakness of a built-in preset on linear data. Either name a candidate (the
   bottom image edge in the pyramid, or `align_image_stack -m` resampling: compare against the
   aligned TIFFs in the kept work folder), or record it in "Open questions" of
   `external-tools-plan.md` so that it is not lost once the branch merges.
4. **About 1.2 million assertions per `[real]` run.** `sampleAt` now does `REQUIRE(format ==
   RgbaF32)` on every call, and the Laplacian loops call it millions of times. It fixed the
   round-3 slowness, but the per-sample assertion adds Debug time and makes the counts in the
   output meaningless. Options: (a) check the format once per image (in `detail` and at the
   start of each test) and make `sampleAt` a plain indexed read, perhaps with an `assert`; (b)
   take a `std::span<const float>` and a width.
5. **The option check does not cover all the Hugin options the panorama uses.** `cpfind
   --multirow`, `autooptimiser -p -l -s` and `pano_modify --canvas=AUTO --crop=AUTO` are not
   checked against `--help`. The Hugin preset run would fail if one were missing, but with a
   less direct message. The `nona` check `find("hdr")` matches any mention of "hdr". Low; add
   them to the list, or accept the end-to-end run as the check.
6. **The CI log shows the versions only on failure.** `WARN` always prints in Catch's console
   output, but ctest captures it unless it runs with `-V` or `--output-on-failure` and fails.
   So a green CI run does not record which enblend or Hugin it ran, which the plan asks for
   ("records the versions"). Options: (a) a separate CI step `enblend --version; enfuse
   --version; nona --help | head -3` (simplest); (b) run this one case with `-V` in CI.
7. **README says the programs are "found on the `PATH`".** `findPrograms` tries the tools
   file's `searchPaths` first (`ExternalTools.h:164`), so "found on the `PATH` or in the folders
   the tools file names" is accurate. Nit.
8. **Doc-comment nits (CLAUDE.md):**
   - The `writeLayer` brief says "covering the columns `[from, to)` only when @p to is below
     the width". The alpha covers `[from, to)` in every case. Suggest "Writes a flat frame with
     alpha, opaque in the columns `[from, to)`".
   - The `SampleType` fields `bits` and `format` have no `///<` comments.
   - The plan's test names "nona keeps float…", "The focus-stack preset takes each band…" and
     "In flat regions…" are merged into one case, whose name no longer carries "(≥ 90 %)". That
     is fine once finding 1 updates the plan.
9. **ADR 063 status "accepted" before the first CI run.** It now says so explicitly ("no CI run
   has happened yet"), which is acceptable. The plan's acceptance ("passes on Linux CI") stays
   open until the first green run. This is a reminder, not a defect.

### Not findings (checked)

- `SKIP` returns 4. Catch2's `catch_discover_tests` adds `SKIP_RETURN_CODE 4` to the
  `arraw-tests` `[slow]` registration, so a machine without the tools reports Skipped. The
  `[slow]` label keeps them out of `just test-fast`, but CI's `ctest --preset debug` runs them.
- `tools/ci/install-deps.sh` installs `hugin-tools enblend enfuse`. Only the Linux job sets
  `ARRAW_REQUIRE_MERGE_TOOLS`.
- `FocalLengthIn35mmFilm` written with Exiv2 is justified: `CaptureOverrides::focalLength35mm`
  is written only when the source lacks the tag (`MetadataEmbedding.cpp:253`), and the comment
  says so.
- The Gaussian-blurred out-of-focus frames address round-3 option (c). The blurred frames keep
  about 0.5 % of the energy, so the frames are clearly told apart (`blurredBest < 0.2 * sharp`).
- ADR 006, README and the CLI help agree: `tool list|show|run`, the result is placed beside the
  first input, and missing programs are a usage error (2).
- Unchanged by choice, not raised again: `<tiffio.h>` in the public-arraw group (a
  `.clang-format` category limitation); `"Fixtures.h"` in `SyntheticScenes.cpp` (`tests/` is not
  an include directory); `align_image_stack -l` has no control (documented in the test).

## B11 — Real tools, CI and docs (round 2)

(Second round of the fresh review series that starts at the second "round 1" above.) Reviewed
`git diff HEAD` plus the untracked `tests/support/SyntheticScenes.{h,cpp}` and
`tests/test_ExternalToolsReal.cpp`. Ran `ARRAW_REQUIRE_MERGE_TOOLS=1 arraw-tests "[real]"
--durations yes` (container-debug, binary newer than the sources): 10 cases and 298 assertions
pass in about 5 s. The Laplacian energy kept is 102.9 %, 99.5 % and 84.7 % (top, middle and bottom
band). The production change is still only `--contrast-edge-scale=0.3`. The unit test, ADR 063,
the hook plan and `external-tools-plan.md` (now including its sketch) all match it. There are no
threading or lifetime concerns. The float log(1 + v) mixing is documented and tested as the user
decided (2026-12-20), so it is not raised again.

Round-1 (fresh) items fixed: the threshold is now 0.81 with a derivation, and plan lines 312 and 782
state the energy criterion; there is an upper cap of 1.15; the bottom band's shortfall is in "Open
questions" with candidates named; `sampleAt` is a plain read with an `assert`; the README names
the tools file's folders; `writeLayer` and the `SampleType` fields have briefs.

### Findings, most severe first

1. **The 0.81 energy threshold equals "90 % from the sharp frame" only for a uniform soft mix,
   not for the binary selection that `--hard-mask` produces.** The test comment derives 0.81 from
   a band that is `w` sharp plus `(1 - w)` blurred everywhere, whose energy is `w²`. With
   `--hard-mask` the finest pyramid level, which holds almost all of the 3x3 Laplacian energy,
   picks one frame per pixel. Then energy is close to the *share of pixels* taken from the sharp
   frame. So 0.81 accepts a band in which only about 81 % of the pixels come from the sharp frame.
   The bottom band (84.7 %) is in that range. It is consistent with round 3's 74 % under a weight
   bound, and below the plan's 90 % under the pixel reading. The plan's sentence "comes at least
   90 % from the frame in which it is sharp", next to the new "(0.9²)", therefore claims more than
   the test shows. Options:
   (a) state both readings in the plan and the test comment: "≥ 81 % energy, which is 90 % weight
   for a soft mix and about 81 % of the pixels for a hard mask". Then record that the bottom band
   meets the first reading and not the second;
   (b) measure the pixel share directly. The Laplacian energy in small windows (for example 7x7),
   compared with each source frame's, gives a per-window winner; require ≥ 90 % of windows;
   (c) try fallback (a) `--gray-projector=l-star` on the bottom band (cheap with `keepWorkdir`) and
   record the number, so that the decision to skip B11b rests on a measurement.
2. **ADR 063 says the tests "confirm `align_image_stack -l`", but the test says it does not.** The
   ADR's section 4 reads "The real-tool tests … confirm `nona -r hdr`, `align_image_stack -l`, the
   identity blend space …". The test's own comment says "the aligner leaves the values alone with
   or without `-l` … so this guards the values, not the option". Reword the ADR as "confirm that
   `align_image_stack` leaves linear float values alone (with or without `-l`)", or rename the
   test so that it does not imply a control.
3. **The energy metric has a 15 % allowance for artefacts and no check that the detail comes from
   the sharp frame.** The top band is at 103 %, so something adds high-frequency energy (mask seams
   or pyramid ringing). The cap at 1.15 bounds that, but a band with, say, 75 % of its pixels from
   the sharp frame plus 8 points of seam energy still reaches 0.81. Round-1 (fresh) option (b), a
   normalised correlation of the result's Laplacian with the sharp frame's (≥ 0.9), would tell
   "the sharp frame's detail" apart from "some detail". It is about 10 lines in `detail`. Low,
   because the measured values are not near that case.
4. **The `blurredBest < 0.2 * sharp` guard does not protect the comment's derivation.** The
   comment relies on the blurred frames holding "under 1 %". The cross term
   `2w(1 - w)·<L_sharp, L_blurred>` is negligible only then. At 20 % it can add up to about 8
   points at `w = 0.9` and break the `w²` equivalence. The measured value is 0.5 %, so tighten the
   guard to `< 0.02 * sharp` to match what the comment assumes. Nit.
5. **The versions are still not in a green CI log** (round-1 fresh item 6, not addressed). `WARN`
   prints `enblend 4.2` and `nona/align_image_stack/pto_gen version 2025.0.1…` (verified), but ctest
   shows the output only for failing tests. The plan asks B11 to record the versions on CI. The
   simplest fix is a CI step before Test: `enblend --version | head -1; enfuse --version | head -1;
   nona --help 2>&1 | grep -m1 version`.
6. **Status claims ahead of CI.** `external-tools-plan.md` marks steps 1 and 4 "(done,
   2026-12-23)", and the hook plan says "every case below passes on the installed versions". Both
   are true locally. The acceptance criterion "passes on Linux CI" is still open (the ADR status
   says so; the plans do not). Add "(CI pending)" or flip the marks after the first green run.
   Nit.
7. **Unwrapped Markdown lines.** The new sentence in the hook plan's "B11 result" paragraph (line
   280, about 330 characters), the long line in ADR 063 section 4 ("the bottom band keeps less …",
   about 170), the plan's test-list line 782 and the README line "`hugin` on Fedora) …" (about
   135) break the wrapping of the surrounding text. Nit.
8. **Still open by choice (not raised again):** the `--help` checks do not cover `cpfind
   --multirow`, `autooptimiser -p -l -s` or `pano_modify --canvas/--crop`, and `nona`'s `"hdr"`
   match is loose (the end-to-end Hugin run is the check); `<tiffio.h>` sits in the public-arraw
   group (a `.clang-format` limitation); `"Fixtures.h"` in `SyntheticScenes.cpp` (`tests/` is not
   an include directory); `ARRAW_REQUIRE_MERGE_TOOLS_OR_SKIP` duplicates the lensfun gate's shape.

### Not findings (checked)

- Includes and briefs in the new files follow CLAUDE.md (apart from the items above). Test helpers
  are in `arraw::test`, and nothing new enters the public API.
- `install-deps.sh` installs `hugin-tools enblend enfuse`; only the Linux job sets
  `ARRAW_REQUIRE_MERGE_TOOLS`. The `[slow]` registration runs these tests in CI and skips them
  without the programs.
- The panorama level check scans the whole flat middle row, so it catches a gain mismatch of any
  frame. The flat ends agree with matching to the darker frame (`0.5 * sceneLevel`).
- The `pto_gen` probe uses a custom tool with the fake merge step, so it exercises the real frame
  export and EXIF (the 200 mm `FocalLengthIn35mmFilm` written with Exiv2, as the comment explains).

## B11 — Real tools, CI and docs (round 3)

(Third round of the fresh review series that starts at the second "round 1" above.) Reviewed
`git diff HEAD` plus the untracked `tests/support/SyntheticScenes.{h,cpp}` and
`tests/test_ExternalToolsReal.cpp`, against the hook plan (B11 and "Real tools on linear data"),
ADR 063 and the B11 step entry. The only production change is still `--contrast-edge-scale=0.3`
in the focus-stack template, and the unit test, ADR 063 and both plans match it. There are no
threading or lifetime concerns: the tests are single-threaded and each uses its own `TempDir`. The
float log(1 + v) mixing is documented and tested as the user decided (2026-12-20), so it is not
raised again.

Round-2 items fixed: both readings of 0.81 (90 % for an even mix, about 81 % of the pixels under
`--hard-mask`) are in the test comment, ADR 063 and the plan; `--gray-projector=l-star` and
gamma-encoded frames were measured and recorded (no improvement), which settles the plan's
condition for skipping B11b; ADR 063 no longer claims the tests confirm `-l`; the blurred-frame
guard is `< 0.02 * sharp`; a CI step prints the versions; the plans say "CI has not run yet".
I checked locally that the CI step's `head -n 3` contains the version line of each program
(`enblend 4.2`, `enfuse 4.2`, `nona version 2025.0.1…`, `align_image_stack version 2025.0.1…`).

### Findings, most severe first

No correctness bugs, no broken promises. All remaining items are low or nits.

1. **The CI comments now sit above the wrong step** (`.github/workflows/ci.yml`). The comment
   block about `arraw-gpu-tests`, lavapipe, `ARRAW_REQUIRE_LENSFUN` and `ARRAW_REQUIRE_MERGE_TOOLS`
   describes the `Test` step, but the new `Merge tool versions` step was put between that block and
   `Test`. Its own two comment lines are mixed into the block. A reader sees the GPU and lensfun
   notes as if they described the version step. Fix: move `Merge tool versions` with its own two
   lines above the block, so the block stays directly above `Test`. Low.
2. **Unused include.** `test_ExternalToolsReal.cpp` includes `"support/Fixtures.h"` but uses
   nothing from it. `fixture()` is called only in `SyntheticScenes.cpp`, which includes the header
   itself. Remove the include. Nit.
3. **Round-2 item 3 (where the detail comes from) is still open.** The energy check is bounded
   from 0.81 to 1.15, but it does not check that the detail is the sharp frame's. A normalised
   correlation of the result's Laplacian with the sharp frame's (for example ≥ 0.9) in `detail`
   would cost about 10 lines. The measurements (the blurred frames keep 0.5 %, the result is 0.85
   to 1.03) are far from a case where this would matter, so accepting it as is is reasonable.
   If you do accept it, say so, and it will not be raised again. Low.
4. **Doxygen nits (CLAUDE.md).** The `ARRAW_REQUIRE_MERGE_TOOLS_OR_SKIP` comment has no `@brief`,
   unlike every other comment in the file. `seamWidth`, `seamFrom`, `seamTo` and `seamRow` have no
   briefs, although `linearRawPhotometric` and the `SyntheticScenes.h` constants do. Nit.
5. **Markdown wrapping.** These new lines break the wrapping of the text around them: the README
   line "`hugin` on Fedora), **enblend** and **enfuse**; they are optional and found in the
   folders…" (118 characters), the hook plan's "binary only at the finest pyramid level, and
   coarser levels still mix frames. Test: …" (125), and the B11 "Docs:" bullet, which now breaks
   after "(CI has not run" / "yet); `desired-features.md`" / "(\"What it is not\"…". `just format`
   does not cover Markdown. Nit (round-2 item 7, partly fixed).
6. **Still open by choice (not raised again):** `<tiffio.h>` in the public-arraw include group (a
   `.clang-format` category limitation, as in `test_ExternalToolRun.cpp`); `"Fixtures.h"` without
   `support/` in `SyntheticScenes.cpp`; the `--help` checks do not cover `cpfind --multirow`,
   `autooptimiser -p -l -s` or `pano_modify`, and the `nona` `"hdr"` match is loose; there is no
   control for `align_image_stack -l` (the test and ADR say so); the "5 %" float section only
   documents behaviour (its comment says so).

### Not findings (checked)

- The plan's twelve test cases are present. "Frames a stop apart" is a `SECTION` of the Hugin
  case, which still runs once, and checks both the step and the level along the whole flat middle
  row.
- `install-deps.sh` installs `hugin-tools enblend enfuse`, and only the Linux job sets
  `ARRAW_REQUIRE_MERGE_TOOLS`. The `|| true` on each version line covers the whole pipeline, so a
  tool that changes its output or exits non-zero on `--help` cannot fail the job.
- ADR 006's `tool` note agrees with `ToolCommand.cpp`: missing programs are reported by name as a
  usage problem, and the result is placed beside the first input.
- The built-ins are not stored in `external-tools.json`, so the template change reaches existing
  users without a migration.
- The new code is in `arraw::test` and adds nothing to the public API.

## B11b — Masks from a perceptual projection (contingent) (round 1)

No findings: there is nothing to review. `git diff HEAD` is empty and there are no untracked
files; HEAD is still 33e8521 (B11).

That is what the plans call for. B11b runs only if B11 shows that `enfuse` ranks contrast badly
on linear data and `--gray-projector=l-star` does not fix it (external-tools-hook-plan.md, B11b).
B11's measurements, recorded in the plan ("B11 ..." table, lines ~280-297), rule that out:
- `l-star` gives the same energies as the template (1.030 / 1.009 / 0.874).
- Gamma-encoded frames do worse on the bottom band (0.847).
- The plan says "B11b (masks from a perceptual projection) is not needed". The bottom band clears
  the 0.81 criterion by about 4 points.

`tests/test_ExternalToolsReal.cpp` (around line 614) already checks `kept >= 0.81 * sharp` and its
comment explains why neither fallback is used, so the reason for skipping is pinned by a test.
Nothing in `src/`, `include/` or `tests/` adds `{inputs:perceptual}`, `--save-masks` or
`--load-masks`, so the step was not started by mistake.

Optional, not a defect: the step-order table (row 29) still lists B11b as "only if B11 needs it".
A short "skipped: B11 showed it is not needed" there and in the "Files touched" table would make
its status clear without reading the B11 section. Docs only.

Verdict: skipping B11b is correct and nothing needs fixing.
