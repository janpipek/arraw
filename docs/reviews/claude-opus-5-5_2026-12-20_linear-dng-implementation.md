# Review: linear DNG and external tools, implementation (claude-opus-5-5, 2026-12-20)

## L1 — Linear camera-space rendering, with blown pixels neutralised (round 1)

Scope: `git diff HEAD` plus `tests/test_LinearRender.cpp`, against `docs/ideas/linear-dng-plan.md`
(L1, "The linear plan", Review resolution 1 and 13), ADR 064 section 2 and the L1 entry of
plan-steps-2.json. Overall the step does what the plan asks: `Rendering` and
`RenderRequest::rendering`, `ProcessingPlan::rendering` compared before the stages (so linear and
developed checkpoints never match), the pointwise block reduced to `gain × diag(delta)`, effects
emptied, `ClipTarget::LargestChannel` on both backends with the GPU field in the old padding word,
tagging in `develop` and `Renderer`, and refusals in `developUntil`, `resumeFrom` and
`resumeOrDevelop`. The developed path is unchanged: default `ClipTarget::White`, and `blendClipped`
returns `whitenClipped` exactly. No threading or lifetime problems found. Findings, most severe first:

1. **Medium: the device entry points take a linear request that the CPU refuses, and tag it
   wrongly.** `developOnGpu` (both overloads, any `stopAfter`), the resume overload and
   `resumeOrDevelopOnGpu` (`src/gpu/GpuDevelop.h`) have no `refuseLinear`. Because
   `plannedRequest` now keeps `rendering`, they build linear checkpoints and device ladders, and
   their results and checkpoints are tagged in the working encoding while holding camera values.
   `canResumeFrom` can also answer `true` for a linear request (it only plans) where `resumeFrom`
   would refuse. Only `Renderer::develop` retags. Today nothing in the app sends a linear request
   down those paths, so nothing breaks yet, but the two backends no longer agree, and a later front
   end (B7/L3 previews) could get a wrongly tagged buffer. Options: (a) refuse `LinearCamera` in the
   GPU checkpoint and ladder entry points as the CPU does (keeping `developOnGpu(..., Effects)` for
   `GpuRenderDevice`), with a test; (b) retag in `GpuRenderDevice::develop` / the readback, not in
   `Renderer`, so the `RenderDevice` contract stays true on its own. (a) is the smaller change and
   matches ADR 064 ("refuse until a front end needs one").

2. **Medium (design, from ADR 061): the linear blend neutralises unclipped pixels that the lens
   pass lifts into the clip band.** `clipSignal` reads the pixel as it enters the chain, after
   denoise, lens and spots. A vignetting correction of 1.6 at the corners lifts an unclipped pixel
   such as `(0.4, 0.6, 0.5)` to `(0.64, 0.96, 0.8)`, `s > 0`, and the linear render removes some of
   its real colour. A developed render has the same flaw, but there it whitens a highlight the
   shoulder has already compressed. Here it feeds a merge or a DNG as wrong colour data. The test
   author worked around it ("Dim enough that the vignetting correction keeps every pixel below the
   clip band", 0.25 scale). Options: (a) accept it and write it into ADR 064 section 2 as a known
   limitation; (b) take the clip signal from the source before the lens gain (would also change
   ADR 061 and need a new GPU input); (c) divide the signal's input by the lens's vignetting gain
   at that pixel. This is for the architect to decide, not a blocker for L1.

3. **Low: `RenderDevice::develop`'s contract is now false for a linear request.**
   `include/RenderDevice.h` still says "The result on the host, as ::arraw::develop would give
   it", but `GpuRenderDevice` returns the working tag and relies on `Renderer` to fix it. Either
   document the exception there (as `Renderer.h` now does) or fix it as in 1(b).

4. **Low: a new public mutator, `ImageBuffer::setEncoding`.** The plan does not ask for one. It
   lets any library user retag samples without converting them, which the public type did not
   allow before. Only `Develop.cpp` and `Renderer.cpp` use it. Options: keep it and say in the
   brief that it does not convert (it does, in its details); make it private with a core-only
   friend or accessor; or build the tagged buffer by moving storage through a private constructor.

5. **Low: `sample()` with a linear request is neither refused nor documented.** `sample` plans
   with the request as given, so a tap on the linear chain returns camera values encoded into the
   tap's encoding (`Tap::CurveInput` would treat them as perceptual working values). Refuse it like
   the checkpoint verbs, or say in `Develop.h` what it returns.

6. **Low (test gap): the `planFor(const Photo&, …)` overloads' linear branch is untested.** They
   resolve the block from `photo.metadata().encoding`, not from decoded pixels, and D-steps export
   through them. One plan-level check (rendering, pointwise toWorking, effects default, JPEG
   refused) would cover it. Also untested: the `Renderer` fallback from a failing device to the CPU
   for a linear request (it is tagged by `arraw::develop`, so this is only a regression guard).

7. **Nit (over-engineering): three helpers for one branch.** `linearPointwiseOf` (optional
   wrapper), `linearPointwiseFor` and `makeLinear` could be one `linearPointwiseFor` called first,
   plus three assignments at the end of each `planFor`. `linearEncodingOf` repeats the
   `CameraNative` check and the "needs a RAW" message. A small shared `cameraOf(encoding)` helper
   would remove the copy.

8. **Nit (Doxygen):** `linearPointwiseFor` and `linearPointwiseOf` have no `@param`. The
   `linearPointwiseFor` sentence "The clip blend is on whatever the shoulder says" reads as if
   the shoulder decides; it means "whatever the shoulder setting". The briefs of `ClipTarget`,
   `Rendering` and `PointwisePlan::clipTarget` ("Where…", "What…") are clauses rather than noun
   forms, though the headers already use that style elsewhere.

9. **Nit (size):** about 950 lines with the test file, against the planned ~550. The test file
   accounts for most of the difference and is proportionate. No action needed.

Tests against the plan's list: everything listed is there, including the two Review-resolution
details (noise reduction off and no pixel in the band for the first test; Filmic Highlights 0 for
the re-develop identity) and the `[gpu]` parity case with blown pixels and three Exposures. The
GPU renderer retag test is a good addition.

## D0 — libtiff in the build (gated) (round 1)

Scope: `CMakeLists.txt`, `tests/CMakeLists.txt`, new `src/core/TiffSupport.{h,cpp}`,
`tests/test_TiffSupport.cpp`. The gate (`find_package(TIFF 4.5)` plus a `FATAL_ERROR` naming the
packages and `just sandbox-build`) matches the plan's intent and is clearer than a bare `REQUIRED`.
`TIFF::TIFF` is PRIVATE and no libtiff type reaches `include/`. Opening goes only through
`TIFFOpenExt` / `TIFFOpenWExt` / `TIFFClientOpenExt` with per-handle handlers that return 1, so
libtiff's global handlers are never called. No behaviour change outside the new files.

1. **`finish()` hides write failures (medium, correctness).** `TiffSupport.cpp:223`: `TIFFClose`
   returns void. It flushes the last directory and strips, and if that fails (for example
   `writeProc` returns -1 on `bad_alloc`, or a tag write is refused) the error only lands in
   `lines`, and `finish()` returns a truncated or corrupt buffer as if it had succeeded. D1/L2 will
   write the DNG/TIFF through this function. Fix: `if (TIFFFlush(state_->tiff) == 0) fail("write
   the file");` before `TIFFClose`. Possibly also fail if any error line came in during writing.
   Add a test, e.g. a strip write with an inconsistent size, or a write after a refused field,
   expecting `finish()` or the write to throw.
2. **Windows: Unicode paths are lost (medium, secondary platform).** `readFile` stores
   `path.string()` (`:180`) and `open` rebuilds `std::filesystem::path(s.label)` for
   `TIFFOpenWExt` (`:160`). On Windows `string()` converts to the ANSI code page: it throws for
   characters the code page cannot hold and otherwise loses them, so `TIFFOpenWExt` gets the wrong
   name. That defeats the reason for using `TIFFOpenWExt`. Fix: keep the `std::filesystem::path`
   in `State`, pass `path.c_str()` (wide on Windows) and build the label from `path.u8string()`
   (or `generic_u8string`) only for messages.
3. **The thread test can pass without per-handle messages (low-medium, test strength).**
   `test_TiffSupport.cpp:132`–`:135` checks only file names, and the label (from `open`, not from
   libtiff) always supplies the own name. If the handlers were not installed, both texts would
   still pass. Add `CHECK(text.find("Not a TIFF") != npos)` for both threads. Better still, add a
   test that installs a counting global handler (`TIFFSetErrorHandler` /
   `TIFFSetErrorHandlerExt`), opens a broken file and checks that the global handler was called 0
   times (restore it afterwards). That is the "nothing is global" promise the step exists for.
   The memory case at `:108` uses a bare `CHECK_THROWS`; check for "Not a TIFF" and "memory" there
   too.
4. **A moved-from or finished handle misbehaves (low, lifetime).** `get()`, `messages()`, `fail()`
   and `finish()` dereference `state_` without a check, so a moved-from handle crashes. `finish()`
   called twice runs `TIFFClose(nullptr)`, a crash. `finish()` on a read or file handle returns
   empty or copied input bytes. Document the preconditions (the handle must be open, and
   `finish()` only for `writeMemory()` handles, once) and assert them, or have `finish()` throw
   when `!inMemory || tiff == nullptr`.
5. **Memory limits on untrusted input (low).** L3 will read the tools' TIFFs through this. In
   libtiff 4.5–4.7 the default per-allocation cap is unlimited unless set. Consider
   `TIFFOpenOptionsSetMaxSingleMemAlloc` (and `…MaxCumulatedMemAlloc` on 4.7+, behind a version
   check) for read handles, so a corrupt header cannot ask for gigabytes. This can wait for L3;
   note it there if you defer it.
6. **Over-engineering nit: the mutex.** A `TIFF*` is single-threaded, and its handlers run on the
   thread that called into libtiff, so the comment "libtiff may report from any thread" is not
   accurate. The mutex costs little but suggests a guarantee that does not exist (concurrent use
   of one handle is still unsafe). Drop it, or reword the comment to "messages() may be read from
   another thread".
7. **Duplicated message joining (nit).** `open` (`:166`–`:172`) rebuilds what `messages()` /
   `fail()` already do. A static helper that formats label + what + lines would remove the
   duplication and keep the two error formats consistent ("cannot open as TIFF" vs "cannot
   <what>").
8. **Style nits (CLAUDE.md).**
   - `TiffSupport.cpp:12` `using namespace arraw;` is unused (it copies Exiv2Support.cpp, so keep
     it if that is the convention).
   - `TiffSupport.cpp` uses `std::uint64_t` without `<cstdint>`. The test uses
     `std::filesystem::path` and `std::runtime_error` without `<filesystem>` / `<stdexcept>`
     (they come in transitively).
   - The anonymous-namespace callbacks `readProc`…`unmapProc` and the private `open` have no
     `///` briefs, unlike `collect` and `Options`.
   - `struct State` is declared in the public section only so that the anonymous-namespace
     callbacks can name it. That is acceptable, but the brief "private to TiffSupport.cpp"
     describes the intent, not the access. Leave it as it is or say so explicitly.
   - The brief on the namespace in the header ("What every use of libtiff shares") is a noun
     form, which is fine.
9. **The plan-steps entry lists `install-deps.sh`, the Fedora spec and `development.md`.** These
   were correctly left out: 7a527a2 already covers them, and the plan's D0 file list (the plan
   wins) does not include them. No macOS list exists yet, which the plan says does not block D0.

Verdict: fix 1 and 2 and strengthen 3 before D1/L2 build on this. 4 is cheap to do now. The rest
are optional.

## D0 — libtiff in the build (gated) (round 2)

Round 1 status: 1 fixed (`finish()` calls `TIFFFlush` and throws on failure before `TIFFClose`).
2 fixed (`State` keeps the `std::filesystem::path`, `TIFFOpenWExt` gets `path.c_str()`, the label
comes from `u8string()`). 3 fixed ("Not a TIFF" is checked for both threads and for memory, and
there is a new test with a counting global handler that expects 0 calls). 4 fixed (`finish()`
throws `std::logic_error` unless the handle is an open in-memory writer, accessors assert, the
preconditions are documented, and a test covers it). 5 deferred with `TODO(L3)`, which is
acceptable. 6 fixed (mutex dropped, comment corrected). 7 fixed (`joinLines` / `describe`).
8 fixed (`<cstdint>`, `<filesystem>`, `<stdexcept>`, briefs on the callbacks and `open`; the
`using namespace` is now used). 9 unchanged and correct.

I checked the gate in the container: `find_package(TIFF 4.5)` accepts 4.7.0, and asking for 9.9
reports "unsuitable version", so the version is really enforced. The `FATAL_ERROR` text names
`just sandbox-build`, which exists. No behaviour change outside the new files. No new blocking
issues.

1. **The flush-failure path is untested (low, test coverage).** `TiffSupport.cpp:250`–`:252` is
   the fix for round 1 #1, but no test reaches it. It is hard to trigger through the public API,
   because `writeProc` only fails on `bad_alloc`. Options: (a) accept it and make sure L2/D1 test
   a refused write end to end; (b) find a directory libtiff refuses to write; (c) add a private
   failure hook (I would not, it is over-engineering for one line). I recommend (a), noted in
   L2's tests.
2. **Warnings and errors are mixed without labels (low).** Both handlers are `collect`, so
   `fail()` / `describe()` show a warning such as "unknown field with tag …" as if it caused the
   failure, and a later caller (L3, reading the tools' TIFFs) cannot tell them apart. A warning
   handler that adds `"warning: "` costs about three lines. Relatedly, `finish()` succeeds even
   if an *error* was reported during writing but every call still returned success. That is
   acceptable as long as callers check return values with `fail()`, as the test does.
3. **The `finish()` test depends on libtiff accepting an incomplete directory (nit, brittle
   test).** `test_TiffSupport.cpp:185`–`:187` writes only `ImageWidth` and expects `finish()` to
   succeed. If a future libtiff refuses such a directory, the test fails with a `runtime_error`
   that has nothing to do with the double-`finish` logic it checks. Use `writeRgb`'s complete
   image, or wrap the first call in `REQUIRE_NOTHROW` so the cause is clear.
4. **No missing-file case (nit, test coverage).** The most common real failure, a path that does
   not exist, takes libtiff's `_TIFFErrorEarly` path through the options' handler, not the
   "Not a TIFF" path. One `CHECK` that `openFailure(dir.file("absent.tif"))` names the file and
   reaches no global handler (inside the guard test) would cover it.
5. **Style nits.** `Options::options` and the test helpers `globalReports` / `countingHandler`
   have no `///` brief (test code, optional). `TiffSupport.h` includes `<tiffio.h>`, so every
   includer needs libtiff's include path. That is fine for a private header whose `get()` returns
   `TIFF*`. The tests need `TIFF::TIFF` for `TIFFSetField` anyway.

Verdict: ready. 1 can be carried into L2's tests. 2 to 4 are cheap and optional.

## L2 — Linear TIFF writing (round 1)

Scope: `git diff HEAD` plus the new `src/core/LinearTiff.{h,cpp}`, about 340 lines. This matches
the step's size and file list. Checked against linear-dng-plan.md (Decisions row "Linear TIFF",
L2), ADR 064 §"Linear TIFF", and the hook plan's run (free-space estimate). The structure is sound:
it encodes before `QSaveFile` opens, so a failure leaves the destination as it was. Metadata goes
through `embedMetadata` with `srgb = false`. It validates separately for camera-native images, and
libtiff is reached only through `TiffSupport`. I found no threading or lifetime problems: the
handle is per call and its handlers are per handle.

1. **Deflate compression contradicts the plan and ADR 064 (medium, spec deviation).**
   `LinearTiff.cpp:87`–`:88` sets `COMPRESSION_ADOBE_DEFLATE` and a horizontal or floating-point
   predictor. The plan (Decisions, "Linear TIFF") and ADR 064's table both say **uncompressed**.
   Consequences: (a) single-threaded zlib on every hook frame and every large export. Noisy linear
   16-bit/float data compresses poorly, so the run is much slower for little gain. (b)
   `PREDICTOR_FLOATINGPOINT` (3) is less widely supported by readers than plain float (some
   non-libtiff readers refuse it). (c) It does not match what the step promised. Options:
   (a) drop both tags, which is the cheapest and follows the spec (recommended); (b) keep deflate
   and amend the plan and ADR 064 with the reason and a test that a reader such as `tiffinfo`, or
   the L3 reader, accepts it.

2. **Alpha is written whenever the buffer has 4 channels, not "only when the pixels have
   transparency" (medium, spec deviation).** `LinearTiff.cpp:81` uses
   `channelCount(image.format()) == 4`. The linear render always returns `RgbaF32`
   (`Develop.cpp` `take()`), so **every** real linear TIFF gets an alpha channel, even a fully
   opaque frame. The plan's Decisions row says "alpha only when the pixels have transparency", and
   the hook plan's free-space estimate counts "plus 2 or 4 when the source has transparency".
   Extra cost: 33 % more bytes per frame, and enblend/enfuse/nona treat the channel as a mask.
   Opaque alpha is harmless there, but it is not what was specified. `ImageExport.cpp` already has
   `isOpaque(image)`, so the fix is to pass `hasAlpha = !isOpaque(image)` into `writeLinearTiff`,
   or compute it there, and write 3 samples otherwise. Add a test for both cases (see 3).

3. **The real layout, RGBA, is untested, and so are the integer inputs (medium, test coverage).**
   Every test uses `RgbF32`. The renderer's actual output, `RgbaF32` with straight alpha, never
   reaches `writeLinearTiff` in a test, so `ExtraSamples` = 2, the 4-sample row stride and the
   alpha values go unchecked. The `RgbU8`/`RgbU16` branches of `fraction()` are not covered
   either. The `cameraImage(PixelFormat)` helper takes a format, but it fills only `RgbF32` and
   returns zeros for the rest, so it looks like coverage it does not give. Suggested tests:
   "An opaque RGBA camera-native image is written with three samples" (after 2), "A transparent
   one keeps unassociated alpha" (checks `TIFFTAG_EXTRASAMPLES` and the 4th sample), and one
   `RgbaU16` input to check the integer path round-trips exactly at 16 bits.

4. **`TIFFSetField` results are ignored (low, correctness).** `LinearTiff.cpp:79`–`:94`. If one
   fails (for example, a predictor or compression the linked libtiff was built without), libtiff
   reports to the handle and returns 0. Writing then goes on with a default value, and `finish()`
   still succeeds, as D0 round 2 #2 notes: "acceptable as long as callers check return values".
   The result is a silently wrong file. Wrap the calls with a small lambda,
   `set(tag, args...) -> if (!TIFFSetField(...)) handle.fail("set tag N")`. Fixing 1 removes the
   likeliest failures.

5. **Peak memory is doubled by copying `vector<std::byte>` into `QByteArray` (low, efficiency).**
   `LinearTiff.cpp:104`–`:105`. For a 100 MP RGBA float panorama (1.6 GB), the vector and the
   copy coexist, and with metadata `embedMetadata` makes a third buffer. Options: return
   `std::vector<std::byte>` and wrap it with `QByteArray::fromRawData` at the call site, which is
   zero-copy while the vector lives; or let `TiffSupport` grow a `QByteArray` directly. Not
   blocking at current frame sizes.

6. **The `exportImage` documentation is now partly stale (nit, docs).** `ImageExport.h`: the
   `@param image` line still says "encoded as sRGB, Display P3, or Adobe RGB". It should add "or
   camera-native (see above)". The `bitDepth` brief is fine.

7. **Style nits in the tests (nit, CLAUDE.md).** In `test_ImageExport.cpp`, the brief of
   `struct ReadBack` is a verb form ("Reads a written TIFF back…"). Classes need a noun form, for
   example "Fields and samples of a written TIFF, read back". `ReadBack::samples()` and
   `readBack()` have no brief. The production code's includes, briefs and namespace are fine.
   `validateExportOptions` now checks sharpening first and gives a new message for 32 bits. That
   only reorders refusals of invalid input, so it is not a behaviour change.

8. **Things I checked that need no change.** `exiv2` rewrites the TIFF and keeps the float
   samples: the metadata test reads back 2.5. The encoding and `embedProfile` options are ignored
   for camera-native images, as documented. `y * perRow` is computed in `size_t`. Validation runs
   before encoding, and the refused cases leave no file (tested). D0 round 2 #1 (a refused write
   tested end to end) is still not covered. It cannot be reached through `exportImage` without a
   failure hook, so I would accept it as is.

Verdict: not ready yet. Fix 1 and 2, or amend the plan and ADR 064 if the deviation is wanted
(ask the user, since both contradict ADR 064's table). Add the tests in 3. 4 is cheap, 5 to 7 are
optional.

## L2 — Linear TIFF writing (round 2)

Scope: `git diff HEAD` plus the new `src/core/LinearTiff.{h,cpp}`. Checked against the plan's L2
step and "Linear TIFF" Decisions row, ADR 064's table, ADR 062 (one export layer), and round 1.

Round 1 status: #1 (deflate) fixed, the file is uncompressed and tested. #2 (alpha) fixed:
`exportImage` passes `!isOpaque(image)` and writes three samples otherwise. Both cases are tested.
#3 (RGBA and integer inputs) fixed for `RgbaF32`, `RgbaU16` and `RgbU16`. #4 (`TIFFSetField`
results) fixed with the `set` lambda. #6 (stale `@param image`) fixed. #7 fixed, except as noted in
5 below. #5 (peak memory) is still open and is repeated as 3 below.

I also linked a probe against the container-debug `libarraw.a` (built after these sources were
last changed). It wrote a transparent `RgbaF32` camera-native image with metadata from
`exif-32x24.dng`, at 16 and 32 bits. `exiftool` confirms that the exiv2 rewrite keeps
`SamplesPerPixel` 4, `ExtraSamples` = unassociated alpha, `SampleFormat` (float or unsigned),
uncompressed, `ColorSpace` uncalibrated, and no ICC profile. The pixels read back unchanged. No
test covers alpha together with metadata; see 4.

I found no correctness bugs, no threading or lifetime problems (the handle is per call, and
encoding happens before `QSaveFile` opens), and no behaviour change for developed images. The
only change there is that 32 bits and out-of-range sharpening are refused earlier, with new
messages.

1. **A NaN sample in a 16-bit file goes through `std::lround(NaN)` (low, correctness).**
   `LinearTiff.cpp:41`. `std::clamp` passes NaN through, and `lround(NaN)` gives an unspecified
   value (FE_INVALID). On x86 that is `LONG_MIN`, which casts to 0; the probe showed NaN → 0.
   Float keeps NaN and negative values, as the documentation says ("keeps every value"). The
   renderer should not produce NaN, so this only matters if it ever does. Options: (a) map
   non-finite values to 0 explicitly in `convertRow`, for example `value >= 0.0F ? min(value, 1)
   : 0`, which also handles NaN; (b) leave it and note it. Negative float values (resampling
   overshoot) are kept in float files. That is consistent with "numbers as they are", but L3 and
   B11 should expect them.

2. **ADR 064's table says "RGB" and does not mention alpha (nit, docs).** ADR 064 line 25 says
   "RGB, 16-bit integer or 32-bit float, uncompressed, …". The plan's Decisions row and the code
   say "alpha only when the pixels have transparency". The plan wins, but the ADR should say the
   same thing, because L3 and the hook read it. Add "alpha (unassociated) only when some pixel is
   transparent" to the row.

3. **The extra full copy in `writeLinearTiff` is still there (low, efficiency; round 1 #5).**
   `LinearTiff.cpp:118`–`:119`. The `vector<std::byte>` from `finish()` is copied into a
   `QByteArray`, so the file exists twice at peak, and three times with metadata. That is about
   3.6 GB at peak for a 100 MP float RGB frame with metadata (1.2 GB per copy). Options as before: let
   `TiffSupport` write into a `QByteArray`, or return the vector and wrap it with
   `QByteArray::fromRawData` while the vector lives. Not blocking at current frame sizes, but the
   hook writes such frames on every run.

4. **Test gaps (low, tests).** (a) No test writes a transparent image *with* metadata. The probe
   shows it works, but the exiv2 rewrite of `ExtraSamples` is exactly the kind of thing a future
   exiv2 update could change, and the hook's frames carry metadata. (b) `cameraImage` fills
   `RgbU8`/`RgbaU8` (`test_ImageExport.cpp:617`–`:628`), but no test uses them, so the 8-bit
   `fraction()` path is uncovered and that helper code is dead. Either add one 8-bit to 16-bit
   case (v × 257) or drop the branch. (c) `readBack` collects `photometric` (`:664`), but nothing
   asserts `PHOTOMETRIC_RGB`. No test asserts `SAMPLEFORMAT_UINT` for 16 bits either. (d)
   `readBack` ignores the results of `TIFFReadScanline` and `TIFFGetField`. A failed read leaves
   zeros, which some assertions (for example `samples[4] == 0`) would accept.

5. **Style nits (nit, CLAUDE.md).** `writeAll` (`LinearTiff.cpp:64`) has no Doxygen brief; every
   other function in the file has one. The `ReadBack` brief says "first-strip samples", but
   `readBack` reads every scanline. Say "The fields and samples of a written TIFF, read back".
   Includes, the `arraw` namespace and the other briefs are fine.

6. **Small simplification (nit).** `exportImage` now has three write branches, and two of them
   repeat the same `output.write`/error code (`ImageExport.cpp:355`–`:375`). Because the linear
   bytes already exist, the linear case could join the metadata branch with one `bytes` variable
   (encoded in memory either way), which leaves two branches. Optional.

Verdict: ready. Round 1's blocking findings are resolved and the step's file list, tests and size
match the plan. Before L3, I would take 2 (ADR wording) and 4a and 4b (one test each). 1, 3, 5 and
6 are optional.
