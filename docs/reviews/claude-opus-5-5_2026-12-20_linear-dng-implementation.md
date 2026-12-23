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

## L3 — Linear TIFF reading (round 1)

Scope: uncommitted `src/core/LinearTiff.{h,cpp}` (`readLinearTiff`, `Layout`, `layoutOf`,
`placeBlock`), `tests/test_LinearTiff.cpp` (new), `tests/CMakeLists.txt`. Checked against
linear-dng-plan "Reading a tool's TIFF" and L3, ADR 064 §5, and plan-steps-2 L3. The file list,
the seven planned test cases and the size (about 180 + 370 lines) match the plan. Probe: enblend
and enfuse 4.2, given two float RGBA TIFFs with unassociated alpha, write LZW, contiguous, one
strip (RowsPerStrip 4096 > height), `ExtraSamples` = 2 and float alpha in 0..1. That is the path
the tests cover, so the reader's assumptions hold for the tools' real output. I found no
blocking issues.

1. **The decoded byte count is not checked (low, robustness).** `LinearTiff.cpp:252`–`:257`
   only rejects `got < 0`. `block` is reused across strips and tiles, so if a codec returns fewer
   bytes than `placeBlock` reads (rows × columns × channels × sample size), the missing part
   holds the previous block's samples and nothing reports it. If `TIFFStripSize`/`TIFFTileSize`
   returns 0 (libtiff's overflow result), `block` is empty and `placeBlock` reads past it. In
   practice libtiff reports short or corrupt strips as errors, so this is hardening. Fix: compute
   the bytes the block needs and `fail("decode the image data")` when `got` is smaller. That one
   check covers both cases. Also hoist `capacity` out of the loops, since it does not change.

2. **First directory, position tags and orientation are silently ignored (low, contract).** Only
   directory 0 is read, so a multi-page TIFF (for example nona's `TIFF_multilayer`) comes back
   as its first layer. `XPosition`/`YPosition` are ignored (enblend writes them as 0 here; nona's
   cropped `TIFF_m` output does not), so a cropped layer comes back at its cropped size with no
   offset. The header documents the orientation case but not the other two. Options: (a) state
   both in the `readLinearTiff` brief and have the hook (B*) check the result's size against the
   reference frame; (b) refuse `TIFFNumberOfDirectories > 1` and a non-zero position, with the
   reason. I prefer (a) plus the size check in the hook, because the hook already knows the
   expected size.

3. **Test gaps (low, tests).** (a) The associated-alpha division is only tested with float
   samples. The integer path (16-bit premultiplied, where the division amplifies quantisation)
   has no test. (b) "An extra sample is read as alpha" checks alpha only in row 0 (`:286`–`:288`),
   so a separate-plane bug in a later strip or plane would go unnoticed. Check all pixels as
   `requirePattern` does for colour. (c) The header promises refusals for YCbCr, half float and
   untyped samples, but only palette, CMYK, 1-bit and signed are tested. One YCbCr or 16-bit
   float case would pin the switch's other branches. (d) No case uses a predictor. LZW or deflate
   with `PREDICTOR_HORIZONTAL`, and `PREDICTOR_FLOATINGPOINT` for float, are common in tools'
   output. libtiff handles them transparently, but one generated case is cheap and covers what
   "any compression" claims. (e) The round trip does not cover `writeLinearTiff(..., true)`
   (with alpha).

4. **Allocation before validation (nit).** `readLinearTiff` allocates `width × height × 16`
   bytes from the header before it decodes anything. A corrupt header with huge dimensions then
   throws `std::bad_alloc`, not the `std::runtime_error` naming the file that the header
   promises. Either catch it and `handle.fail("allocate the image")`, or loosen the `@throws`
   text.

5. **Style (nit, CLAUDE.md).** `Layout` (`LinearTiff.cpp:83`) has briefs for only 2 of its 10
   fields. Add `///<` to `width`, `height`, `bits`, `format`, `samples`, `separate`, `tiled` and
   `alpha` (for example "ExtraSamples meaning of the fourth sample"). In the test, `<type_traits>`
   is missing for `std::is_same_v`, and `<cstring>` is included but unused. Includes,
   quotes/angles, grouping and the `arraw` namespace are otherwise correct. Briefs use the right
   noun and verb forms.

6. **Design (no change).** `Layout` plus one `placeBlock` template over three sample types is
   proportionate: `TIFFReadRGBA*` would lose 16-bit and float, and `TIFFReadScanline` cannot read
   tiles. Reading per handle keeps the libtiff state per call, so there is no threading concern.

Verdict: ready to commit after 1 (one check) and 5. Take 2(a) into the hook step that calls the
reader. 3 and 4 are optional but cheap.

## L3 — Linear TIFF reading (round 2)

Scope: the same uncommitted diff after round 1's fixes (`src/core/LinearTiff.{h,cpp}`,
`tests/test_LinearTiff.cpp`, `tests/CMakeLists.txt`), against linear-dng-plan "Reading a tool's
TIFF" and L3, ADR 064 §5 and plan-steps-2 L3. `just format-check` is clean. The size (about 170 +
380 lines) and the seven planned test names match the plan.

Round 1 status: 1 (decoded byte count, zero capacity, `capacity` hoisted) is fixed. The check
`got >= rows × blockWidth × channels × sampleSize` bounds every read `placeBlock` makes, and
`TIFFStripSize` is per plane for separate planes, so it holds for every layout. 2(a) (first
directory and position tags) is documented in the header. Taking the size check into B7b is
still open for the hook. 3(a) (16-bit associated alpha) and 3(b) (alpha checked on every pixel)
are fixed. 4 is resolved by documenting `std::bad_alloc`. 5 (`Layout` briefs, `<type_traits>`
in the test, and `<cstring>` now used for `memcpy`) is fixed. I found no correctness, threading or
lifetime issues, and no blocking issues.

1. **Remaining test gaps (low, tests).** These are still uncovered from round 1: 3(c) refusal of
   YCbCr and 16-bit float, so the switch's YCbCr branch and the "half float" promise in
   `@throws` are unpinned; 3(d) a predictor (`PREDICTOR_HORIZONTAL` with LZW, and
   `PREDICTOR_FLOATINGPOINT` for float, which is common in tools' output); 3(e) the round trip of
   `writeLinearTiff(..., true)`. New: no big-endian file. Every test file is written in native
   byte order, so the swab path for 16-bit and float is untested. Hugin on macOS or an older
   tool could write `MM` files. One case with mode `"wb"` through `TIFFClientOpenExt` would
   cover it, if `TiffSupport` can pass the mode. Each of these is a few lines on top of
   `writeFile`, using one more `Spec` field.

2. **Unchecked arithmetic on tile geometry (nit, robustness).** `across = (width + blockWidth -
   1) / blockWidth` and `x0 = bx * blockWidth` are `uint32_t`. A corrupt header with a tile width
   near 2^32 wraps `across` to 0. Today that cannot return a silent all-zero image, because
   `TIFFTileSize` then gives an absurd capacity or 0, which throws (`bad_alloc` or "decode the
   image data"). Computing in `std::uint64_t`, or refusing `blockWidth > width` for tiles
   (rounded up to 16), would make that explicit. Optional.

3. **Header contract wording (nit).** `@throws` lists "half float". The code also refuses 64-bit
   float (double) samples and untyped (`SAMPLEFORMAT_VOID`) ones. Writing "float samples other
   than 32-bit" would cover both. The message for untyped samples says "signed or untyped
   samples", which is fine.

4. **Style (nit, CLAUDE.md).** In the test, `Spec` has a brief for only one of its nine fields
   (`extra`). The others (`bits`, `isFloat`, `samples`, `compression`, `tiled`, `separate`,
   `photometric`, `icc`) need `///<` like `Layout` now has. In "A palette, CMYK or 1-bit file is
   refused", the immediately invoked lambda repeats `readFailure`. Use
   `readFailure(writeFile(dir, spec))`. Includes, their grouping and the namespace are correct.

5. **Design (no change).** It stays proportionate: one `Layout`, one `placeBlock` template over
   three sample types, and per-call handles. `memcpy` for the unaligned sample reads is right.

Verdict: ready to commit. 4 is a two-minute fix and worth taking now. 1 is cheap and worth taking
before B7b depends on the reader. 2 and 3 are optional.

## L4 — Linear export settings and the batch (round 1)

Scope: the uncommitted diff (`include/ExportSettings.h`, `src/core/ExportSettings.cpp`,
`src/core/ExportPresetsJson.cpp`, `include/ExportBatch.h`, `src/core/ExportBatch.cpp`,
`src/cli/ExportCommand.cpp`, three test files, the new fixture `v1/linear.json`) against L4 of
`docs/ideas/linear-dng-plan.md`. The core of the step matches the plan. `canonical` is idempotent
and drops linear for JPEG/PNG. `parseOutputEncoding` and `tokenOf(NamedEncoding)` are unchanged.
`camera-linear` and 32 are new values of existing keys, so an older arraw lists such presets as
unusable and the version stays 1. Older files read as before.

1. **Medium: in the CLI, flags given with a linear preset are not canonicalised.**
   `buildArguments` (`src/cli/ExportCommand.cpp:886-889`) takes `optionsOf`/`requestOf` of the
   preset and then writes each flag into `ExportOptions`. It never goes back through
   `ExportSettings` and `canonical`. Before L4 that was harmless. With a linear preset (the
   fixture's "Linear float", or a hand-written one):
   - `--format jpeg` or `--format png` keeps `Rendering::LinearCamera` and bit depth 32 (or 16).
     Each file is decoded and rendered, and then fails in `exportImage` with "A camera-native
     image can only be exported as TIFF" (`ExportProblem::Other`). The CLI's stated rule
     (line 933: "a 16-bit preset's format changed to JPEG is not an error") and the plan's
     "camera-linear with JPEG ... becomes a developed JPEG" both say this export should succeed
     as a developed JPEG.
   - `--encoding display-p3` is silently ignored: the export stays linear.
   - `--sharpen 20` or `--bit-depth 8` fails every file late, not as a usage error.

   Options:
   (a) Rebuild the CLI arguments as an `ExportSettings` (preset, then flags), then
   `canonical` + `validate`, then `optionsOf`/`requestOf`. This is the cleanest fix. It is
   about L5-sized and L5 needs it anyway for `--encoding camera-linear`.
   (b) In L4, have an explicit `--format`, `--encoding` or `--bit-depth` reset
   `render.rendering` to `Developed` and fix the depth, plus a test.
   (c) Defer to L5 and record it in L5's step text. Take (c) only if L5 lands before anyone
   uses linear presets.
2. **Low-medium: the app drops linear when a preset is applied.** `ExportDialog::apply`
   (`src/app/ui/ExportDialog.cpp:442`) and `settings()` do not know `linear` or `floatSamples`.
   Picking a linear preset shows, and exports, a developed sRGB 16-bit TIFF with no notice. The
   plan puts the dialog in L6, so this is a known gap and not a defect of L4. Until L6, the dialog
   could disable or mark presets it cannot represent. Otherwise note in L6 that the gap exists.
   `AppSettings` and Python's `BindExport` field list also omit the new fields (L6 and L7).
3. **Low: the batch test does not show that the file is linear.** "A batch exports a RAW as
   linear TIFF..." only checks `Written` and that the file exists. A developed TIFF would also
   pass. Suggestions:
   - Read the file back with `readLinearTiff`, or check `SamplesPerPixel`/`BitsPerSample` and the
     missing ICC profile, and compare with `renderer.develop` under `LinearCamera`.
   - Add a float case (`bitDepth == 32` in the file).

   The rig's sidecar pushes Exposure, so a 16-bit export may clip. Compare against the same
   render, not against the decode.
4. **Low: a non-RAW input is fully decoded before it is refused with NeedsRaw.** The check sits
   after `loadImage` (`ExportBatch.cpp:205`), so a large TIFF/JPEG is decoded only to be
   refused. It also duplicates the renderer's own `invalid_argument` rule, where the plan said
   "set when the plan refuses". Checking the encoding is more robust than matching an exception
   text, so keep it. The check could move before the decode when `photo` already knows the input
   is not a RAW. Optional.
5. **Low: presets are read inconsistently for linear values on a non-TIFF format.**
   - `{"format": "jpeg", "encoding": "camera-linear", "bitDepth": 16}` loads as a developed sRGB
     JPEG with no diagnostic.
   - The same entry with `"bitDepth": 32` is listed as unusable.

   Either both should load (32 dropped by `canonical` like 16), or both should be refused with a
   reason. The plan's rule (canonicalise) favours loading both. A `SettingMalformed`-style
   warning when camera-linear is dropped would tell the user. Also untested: `"format": "tiff",
   "bitDepth": 32` without camera-linear is unusable. Only PNG is covered.
6. **Nit (CLAUDE.md, Doxygen):** `encodingTokenOf` and `isCameraLinearToken` lack `@param`, and
   their neighbours have one.
7. **Nit:** `canonical` tests `settings.linear` in two separate `if` blocks. The 16-bit rule for
   linear could go into the first block, after the JPEG rule. This works because linear implies
   TIFF.
8. **Nit (API):** inserting `linear`/`floatSamples` between `encoding` and `sixteenBit` changes
   the aggregate's member order. Designated initialisers that list `.sixteenBit` before `.linear`
   no longer compile, and positional initialisation shifts. Everything in the repository builds.
   This only matters if the public order is treated as stable. Appending the new fields at the end
   would avoid it.

Not found: threading or lifetime problems (the change is value types and one check in the
per-file path), namespace or include problems, over-engineering. The `ExportProblem::NeedsRaw`
CLI message is fine.

Verdict: the step itself can be committed. Settle 1 now (option b) or schedule it explicitly in
L5 (options a and c). Take 3 and 5 now; they are cheap.

## L4 — Linear export settings and the batch (round 2)

Scope: the same uncommitted diff after the round 1 fixes, against L4 of
`docs/ideas/linear-dng-plan.md` (and its Review resolution), ADR 062/064, and the L4 entry of the
workflow's step list. How round 1 was resolved:
- 1 is deferred to L5. The plan now says `buildArguments` must go through `ExportSettings`,
  `canonical` and `validate`, and it adds the three CLI tests. That is option (c), and it is fine
  as long as L5 lands before anyone relies on linear presets in the CLI.
- 3 is fixed: the batch tests check 16/32 bits, the IEEE float sample format and the missing ICC
  profile.
- 5 is half fixed: TIFF at 32 bits without camera-linear is now tested. See finding 2.
- 6 is fixed.
- 2, 4, 7 and 8 are unchanged.

`canonical` is idempotent and `validate(canonical(x))` holds for every linear or float
combination. `tokenOf(NamedEncoding)` and `parseOutputEncoding` are unchanged. The switch in the
CLI covers `NeedsRaw`. Python does not bind `ExportProblem`.

1. **Low-medium: the dialog can overwrite a linear preset with a developed one.** This makes round
   1 finding 2 more concrete. Before L4, a hand-written `camera-linear` entry was listed as
   unusable and kept untouched. Now it loads as a user preset. `ExportDialog::apply` and
   `settings()` do not know `linear`/`floatSamples`, so `modified()`
   (`src/app/ui/ExportDialog.cpp:371`, `canonical(chosen_->settings) != canonical(settings())`) is
   true as soon as the preset is picked. The preset shows as modified, and Update is enabled
   (line 412). One click replaces "Linear float" with a developed sRGB 16-bit TIFF. Export from
   the dialog is also silently developed. Options:
   (a) Until L6, have the dialog treat a preset it cannot show (`linear`) as read-only: Update
   disabled, plus a tooltip, or the entry disabled.
   (b) Move L6's representation of `linear`/`floatSamples` (not the UI polish) ahead.
   (c) Accept it. Only hand-written presets are affected until L5/L6, so record it in L6's step
   text.
2. **Low: presets with `camera-linear` on a non-TIFF format are still read inconsistently, and
   now a test pins the inconsistency.** `{"format":"jpeg","encoding":"camera-linear",
   "bitDepth":16}` loads as a developed JPEG with no diagnostic. With `"bitDepth":32` the same
   entry is unusable. The new test ("Likewise a JPEG with camera-linear and 32 bits") asserts this
   as intended. The plan's rule is "camera-linear with JPEG ... becomes a developed JPEG", which
   favours loading both. The 32 check in `EntryReader::read` (`ExportPresetsJson.cpp:72`) depends
   on format and encoding, which `canonical` decides anyway. Options:
   (a) Accept 32 whenever `camera-linear` is given (`floatSamples = true`) and let `canonical`
   drop it with linear. Keep 32 without camera-linear unusable.
   (b) Refuse camera-linear on a non-TIFF format with a reason.
   Either way, a `SettingMalformed`-style warning when canonicalising drops camera-linear would
   tell the user why their preset changed. Also untested: a linear TIFF preset with
   `"bitDepth": 8` or `"sharpening": 40` loads silently as 16-bit with no sharpening. That is
   correct by `canonical`, but nothing tests it.
3. **Low (test gap): the batch never exports linear with metadata on, which is the default path.**
   Both new batch tests set `spec.metadata = std::nullopt`. The app and the CLI export with
   `selectionOf(settings)`, so `embedMetadata` rewrites the libtiff-written linear TIFF. L2 covers
   that in `exportImage` ("Capture metadata is carried into a linear TIFF"), but not through
   `exportPhoto` with the rig's sidecar marks (descriptive metadata). Run one of the two tests with
   the default selection and check the file is still 16-bit and has no ICC profile.
4. **Low (test gap): the linear batch output is not compared with the linear render.** Bits, sample
   format and the missing ICC profile tell it apart from a developed TIFF. Nothing shows that the
   sidecar's state reached the render, or that the size request applies. The fixture's
   "Linear float" preset has a 6000×4000 box, and no batch or render test runs `LinearCamera` with
   `FitInside`. Cheap fix: read the file back with `readLinearTiff` and compare it with
   `develop(..., requestOf(settings))` on the rig's photo, as the PNG reference does.
5. **Nit: `NeedsRaw` is checked after the full decode** (round 1, finding 4). Optional, unchanged.
   Once D3 has non-RAW inputs refused for DNG, a check before `loadImage` will matter more: a
   100 MP TIFF dropped onto a DNG export is decoded only to be refused.
6. **Nit (Doxygen):** `encodingTokenOf` puts `@return` before `@param`. Its neighbours put
   `@param` first.
7. **Nit:** "camera-linear with JPEG is not canonical" passes `.sixteenBit = true` but never checks
   that PNG keeps 16 bits after linear is dropped, or that JPEG loses them. Two `CHECK`s would make
   the test say what canonical keeps.
8. **Nit (unchanged from round 1, 7 and 8):** two separate `if (settings.linear)` blocks in
   `canonical`. The new fields sit in the middle of a public aggregate.

Not found: correctness bugs in the settings, JSON or batch code; behaviour changes to older files
(the fixtures of `[versions]` still read and write identically); threading or lifetime problems
(value types and one check in the per-file path); include, namespace or style violations;
over-engineering.

Verdict: ready to commit. Decide 1 now: (a) is about 20 lines; (c) costs only a line in L6.
Take 3 and 4 if cheap. 2 is a choice of rule, so it needs one decision, not more code.

## D1 — The linear DNG writer (round 1)

Scope: `git diff HEAD` plus the new `src/core/LinearDng.{h,cpp}` and `tests/test_LinearDng.cpp`,
checked against linear-dng-plan.md (D1, "The colour matrix", "The DNG", Review resolution 5 and
14) and ADR 064 §3. The colour science is right. `dngColorMatrixOf` is
`diag(1/d) × R⁻¹ × xyz_rgb⁻¹`. Pixels are `v × min(A′)/A′[c] × alpha`, clipped, and
AsShotNeutral is `A′[g]/A′[c]`. The copied `xyz_rgb` matches the installed LibRaw 0.21.5's
`LibRaw_constants::xyz_rgb` (0.4124564, …; checked by printing it). The plan's "0.412453, 0.357580"
is the stale dcraw value, so the code is right and the plan text is wrong. The tag types match
libtiff's DNG field definitions: rationals are set from float arrays and BaselineExposure from a
double through varargs.

1. **Low-medium: a `"format": "dng"` preset now loads as a usable but broken preset.** D1 teaches
   `parseImageFileFormat` "dng", as the plan says. Before D1 such an entry was "unknown format" and
   listed as unusable. Now `ExportPresetsJson.cpp:54` accepts it. `canonical`
   (`ExportSettings.cpp:40`) drops `linear` for any non-TIFF format, and `validate` passes. The
   result is a developed DNG preset, and every file exported with it fails in `exportImage` with
   "Only a camera-native image can be exported as DNG" (or "A DNG is exported with 16 bits"). In the
   export dialog, `indexOf(formats, Dng)` falls back to 0. The preset then shows as JPEG and as
   modified, and Update overwrites it as a JPEG preset (the same mechanism as L4 round 2, finding 1).
   `AppSettings.cpp:217` cannot restore it, and the CLI's `--export-preset` takes it and fails every
   file. Only hand-written presets are affected until D3. Options:
   (a) Bring D3's settings rule forward now (about 5 lines). In `canonical`, `format == Dng` forces
   `linear = true`, `floatSamples = false` and `sixteenBit = true`. `validate` then accepts a linear
   DNG. The batch then writes a working DNG, and the dialog problem waits for D3/L6.
   (b) Until D3, have the presets reader report `"format": "dng"` as unusable (one line, removed in
   D3).
   (c) Accept it and add a line to D3's step text.
2. **Low (test gap): nothing shows that `dngCameraOf` reaches the file.** The rawimport section
   checks `exif.make == "Arraw"`, but exiv2's capture group copies Make/Model anyway. That check
   still passes if `dngCameraOf` returns `{}` (for example, if `readExif` throws and the catch
   swallows it). Add a check that `UniqueCameraModel` of that export is `"Arraw Fixture One"`, read
   with `TiffHandle::readFile`. Also add one case with the capture group off, which gives
   `"arraw linear"` and no Make.
3. **Low (test gap): the DNG tags are not checked after the exiv2 rewrite.** The tag test,
   BaselineExposure and AsShotNeutral are tested only on `writeLinearDng`'s bytes or on an export
   without metadata. Through `embedMetadata`, only the matrix and neutral are checked, indirectly,
   by LibRaw. The plan leaves "the DNG tags and strips survive" to D2. In D1, the same rawimport
   section could read BaselineExposure (export it with, say, 1.5), WhiteLevel and
   UniqueCameraModel back from the embedded file for about 6 lines, so the D2 risk shows up a step
   earlier.
4. **Nit: `exportImage(native, "x.dng", {})` throws because `ExportOptions::bitDepth` defaults to
   8.** DNG has only one depth. Requiring the caller to say 16 gives no value, and every D3 front
   end has to remember it (`optionsOf` gives 8 unless `sixteenBit`). Options: ignore `bitDepth` for
   DNG and document that, or leave it to option (a) of finding 1 (`canonical` sets `sixteenBit`).
5. **Nit: `UniqueCameraModel` repeats the make when the model already contains it.** For
   example, "Canon Canon EOS 80D" or "NIKON CORPORATION NIKON D850". This follows the plan's
   `"<Make> <Model>"`, but Adobe's convention (and DCP matching) is "Canon EOS 80D". Dropping a
   leading make (case-insensitive, first word) from the model is about 4 lines. It is harmless
   until a DCP is in scope, so decide this when D2 tests the real-camera case.
6. **Nit (test gaps, cheap):** `writeRows<std::uint8_t>` is never run (no RgbU8/RgbaU8 input).
   The NaN-to-black branch is never run. A three-channel (no alpha) input is never written
   directly (`stride == 3`). One extra `cameraImage`-style helper for RgbU8 covers the first and
   third.
7. **Nit: `.dng` destinations of developed images now get a different error.** In
   `extractImageFileFormat`, `arraw export in.cr2 out.dng` (CLI) and Python `save("x.dng")` used to
   fail with "unsupported extension". Now they fail with "Only a camera-native image can be exported
   as DNG", which no front end can produce until D3. This is acceptable as a transition, and noted
   so that D3's CLI test ("A JPEG input to a DNG export fails…") does not pin the interim message.
8. **Nit: `dngCameraOf` reads the source's EXIF a second time** (`embedMetadata` reads it again).
   This costs one exiv2 open per DNG export, which is negligible next to the render. Passing the
   names out of `embedMetadata` would couple the two, so leave it.

Not found: correctness bugs in the matrix, scaling, neutral or clipping. No behaviour change for
TIFF/PNG/JPEG exports: the new `ExportOptions` field is last, and the switches gained cases. No
threading or lifetime problems: the writer is pure and works on value types, and the libtiff
handle is RAII. No include-order, namespace or Doxygen violations: briefs are noun and verb forms,
and `<ExifInfo.h>` is in its own public group. No over-engineering: the signature
`(image, baselineExposure, DngCamera)` is simpler than the plan's `(image, options, makeModel)`,
which is fine. Size is about 590 lines including the test, close to the plan's 500.

Verdict: ready to commit after deciding finding 1. (a) is the smallest change that makes the new
token safe, and it is D3's rule anyway. Findings 2 and 3 are about 10 lines of test and worth
taking now. The rest is optional.

## D2 — A linear DNG reads back as a raw (round 1)

Reviewed: the uncommitted `src/core/RawImport.cpp`, `tests/CMakeLists.txt` and the new
`tests/test_LinearDngRoundTrip.cpp`. I checked them against linear-dng-plan.md (D2, Risks, Review
resolution 1, 5 and 11), ADR 064 and the plan-steps entry. There is no correctness bug and no
behaviour change: `use_camera_matrix = 1` is LibRaw's default, and it is set before `open_file`,
as resolution 11 asks. The writer needed no fix. All ten planned tests are present. The fixtures
include a Bayer one, the 80D Make/Model and exiv2's rewrite. Their tolerances are derived
(`quantumOf`) rather than guessed. Lifetimes in the thumbnail test are sound: the worker is
destroyed before the mutex and vector its callback captures.

1. **Low (test gap): "The film strip lists the DNG as a RAW" does not show that it is listed as a
   RAW.** In a folder with one file, that file is the shot's primary whatever its kind.
   `formatLabel` == "DNG" comes from the extension. `readImageMetadata` giving `CameraNative`
   shows that it decodes as a raw, not how the film strip groups it. Fix: also write
   `IMG_0001.jpg` beside it. Then check that `listShots` gives one shot with the DNG as primary
   and the JPEG as its companion. That pairing happens only when the DNG counts as a RAW (Shot.h,
   `groupShots`).
2. **Nit (docs): the new line cites ADR 005, but ADR 005 does not record it.**
   `applyDecodeSettings` says "Every value here is a decision … ADR 005 records them", and the new
   comment in `openFile` points to ADR 005 for "every parameter set". ADR 005 never mentions
   `use_camera_matrix`; only ADR 064 (line 98) does. Options:
   (a) add one sentence to ADR 005's decode settings;
   (b) cite only ADR 064 in the comment.
3. **Nit (test duplication / size): the EXIF test repeats D1's capture-off case.** The tail of
   "The colour matrix and neutral survive the EXIF embedding" exports again with
   `selection.capture = false` and checks for `"arraw linear"` and no Make. `test_LinearDng.cpp`
   (around lines 285–292) already does this as the fix for D1 round 1, finding 2. Dropping it here
   and the unused helper scaffolding brings the file closer to the planned ~350 lines (it has 484).
4. **Nit (includes): `"ProcessingPlan.h"` is unused, and `<ColorSettings.h>` is missing.** Nothing
   from `ProcessingPlan.h` is used. `WhiteBalanceMode` comes from `<ColorSettings.h>`, which only
   arrives through `<DevelopSettings.h>`.
5. **Informational: the RawImport line cannot be caught by a test.** It sets LibRaw's own default,
   so deleting it changes nothing that a test can see. "The embedded matrix is used because
   use_camera_matrix is set before opening" checks LibRaw's behaviour: 0 before `open_file`
   switches to the table, and 0 after it is ignored. It does not check arraw's line. That is
   inherent and acceptable (resolution 11: "no behaviour change"). The 80D test does catch a
   future change to 0 in `openFile`. No action needed.

Verdict: acceptable as is. Finding 1 is worth the few lines it needs. Findings 2–4 are cleanup.

## D2 — A linear DNG reads back as a raw (round 2)

Reviewed: the uncommitted `src/core/RawImport.cpp`, `docs/adr/005-raw-import-through-libraw.md`,
`tests/CMakeLists.txt` and the new `tests/test_LinearDngRoundTrip.cpp`. I checked them against
linear-dng-plan.md (D2, Risks, Review resolution 11), ADR 064 and the plan-steps entry.

All round 1 findings are resolved:
- (1) The film-strip test now puts `IMG_0001.jpg` beside the DNG. It checks that the JPEG becomes
  the DNG's companion and that the label is `DNG+JPEG`, which shows that the DNG is grouped as a
  RAW.
- (2) ADR 005 now records `use_camera_matrix = 1` and why it is set in `openFile`.
- (3) The duplicated capture-off check is gone.
- (4) `"ProcessingPlan.h"` is gone and `<ColorSettings.h>` is included.

There is still no correctness bug and no behaviour change. The value is LibRaw's default, it is set
before `open_file`, and for a DNG LibRaw always uses the embedded profile when the value is 1. The
writer needed no fix. Linking `${ARRAW_LIBRAW}` into the tests is safe because `arraw` is static,
so there is no second LibRaw copy behind a shared-library boundary. The thumbnail test's lifetimes
are still sound: `worker` is declared after the `mutex` and `results` its callback captures, so it
is destroyed first. The "Rendered without noise reduction" comment is accurate, because
`DevelopState{}` has noise reduction off and only `defaultStateFor` turns it on for a raw.

1. **Nit (Doxygen): `balancedAt` has a noun brief.** "Settings with a custom white balance." is a
   function brief, so CLAUDE.md asks for a verb form, e.g. "Builds settings with a custom white
   balance." `rgbCamOpenedWith` documents `beforeOpening` but not `useCameraMatrix`. That is
   optional, but it is the only helper that documents one parameter and leaves out another.
2. **Nit (size): 479 lines against the planned ~350.** Most of the excess is the EXIF test's
   libtiff read-back (about 60 lines) and the thumbnail wait loop. Both are justified by the plan's
   test list. Accept it as is; I do not recommend a trim that would weaken either test.
3. **Informational (carried over from round 1, finding 5): no test can catch arraw's line itself.**
   The `use_camera_matrix` test checks LibRaw's behaviour, not `openFile`. Deleting the line
   changes nothing, because it is the default. The 80D test catches a future change of the value
   to 0. This is inherent; no action needed.

Verdict: ready to commit. Finding 1 is a one-line fix; finding 2 needs no action.

## D3 — DNG as an ordinary export; destinations that move a sidecar (round 1)

Scope: `git diff HEAD` plus `tests/fixtures/config/export-presets/v1/dng.json`, checked against
linear-dng-plan.md (Decisions row "A destination that moves a sidecar", step D3, Review resolution
finding 4), ADR 064 §6, ADR 062 and plan-steps-2.json. The settings side (`canonical`, `validate`,
`optionsOf`, the token, the preset fixture) matches the plan. The findings are about the sidecar
rule.

1. **High: the app's single-photo export now fails when the user accepts the name it suggests.**
   `MainWindow::exportPhoto` (`MainWindow.cpp:3504`) suggests `suggestedPath(photo, format)`, which
   is the photo's own folder and stem, and then queues a batch of one with an *explicit*
   destination. Preflight numbers only unnamed items, so an explicit destination that moves a
   sidecar always gets `MovesSidecar`, and `runExportBatch` fails it, even under
   `DuplicateNames::Number` and `CollisionPolicy::Overwrite`. Example: open `IMG_1.jpg`, choose
   Export as TIFF, keep the suggested `IMG_1.tif`. Before this step it was written. Now it fails
   with "would change the sidecar name", after the user has already picked the name. L6 will hit
   the same thing for DNG beside a RAW. The plan only says "numbered under Number", which
   doesn't cover explicit destinations. The header doc (`ExportBatch.h`, "Under
   DuplicateNames::Number the name is numbered past such stems") reads as if it does. Options:
   (a) have the app suggest a name that preflight accepts (`IMG_1_2.tif`) by exposing a
   "free name" helper over `SidecarMoves`; (b) run preflight before the save dialog and warn there;
   (c) number explicit destinations too under Number (this changes the meaning of explicit
   destinations, so probably not). At minimum, the header should say that explicit destinations
   are never numbered, and a test should cover an explicit destination under Number.

2. **Medium (decision still open, and the implementation picked a side): the rule protects images
   that have no settings to lose.** The plan (line 382) and ADR 064 §6 say the narrowing question
   is "settled by the architect before D3". No decision is recorded. The code documents the wide
   rule as a known widening. In practice the rule is even wider than the documented
   `IMG.JPG.xmp` case: it also fires when the same-stem image has no sidecar at all, so nothing
   would be detached. That is why `test_Cli.cpp` had to move two existing tests into a second
   folder. A common workflow, exporting the same shots as JPEG and as PNG/TIFF into one delivery
   folder, now fails per file in the CLI (Refuse) and is silently numbered in the app (`_2`
   names). A RAW folder that already holds an older `IMG.tif` export now gets `IMG_2.jpg` for a
   plain JPEG export, although "a JPEG beside its RAW is not in the way". Suggested narrowing,
   which follows `sidecarPath` exactly: a destination is in the way only if the image's *current*
   `sidecarPath(image)` exists and would change, or if the new file is a RAW and an orphaned or
   other image's `<stem>.xmp` exists for it to adopt. This also settles the architect's
   `IMG.JPG.xmp` note. It needs the architect or user to choose; ask before changing it.

3. **Low: the folder cache folds letter case on case-sensitive file systems.**
   `SidecarMoves::imagesIn` keys `folders_` by `nameKey(pathKey(folder))`, which lower-cases the
   whole path. On Linux, `/out/A` and `/out/a` are different folders but share one listing, so a
   batch with explicit destinations in both gets the wrong verdict for the second (a false
   `MovesSidecar`, or a missed one). Key by `pathKey(folder)` (already canonical) without
   lower-casing.

4. **Low (tests): the DNG export is tested only with metadata off.** The step's goal includes
   "exportPhoto passes the photograph's EXIF source and baselineExposure 0". `dngSpec` sets
   `spec.metadata = std::nullopt`, so `dngCameraOf` returns an empty camera, and no test checks
   that a batch DNG carries the source's Make/Model/UniqueCameraModel, its EXIF, or
   `BaselineExposure` 0 in the file. The settings test checks only `options.baselineExposure`.
   Add one batch case with the default metadata selection that reads these back.

5. **Low (tests): the sidecar assertions are weak.**
   - "A DNG beside a RAW of the same stem…": `IMG_1.CR2` has no sidecar, so
     `sidecarPath(beside) == before` would also hold for a few wrong implementations. The test
     also doesn't check the half of the rule that matters most for DNG, that the new RAW does not
     adopt `IMG_1.xmp`. Write `IMG_1.xmp` by hand, then assert it is still the CR2's sidecar and
     that `sidecarPath(IMG_1_2.dng)` is not it.
   - "A TIFF export of a JPEG beside it is numbered" checks the name but not the JPEG's sidecar
     (give it a rating, as the DNG/JPEG case does).
   - Nothing covers an explicit destination (see 1), or two RAWs (a `.dng` export beside an
     existing `.dng` of another case, `img_1.DNG`).

6. **Nit: the extension list is duplicated.** `otherImageExtensions` in `ExportNaming.cpp` copies
   `otherExtensions` in `Sidecar.cpp` "as `sidecarPath` knows them". If one changes without the
   other, the rule silently diverges from `sidecarPath`. Move the list to one private header (for
   example next to `rawimport::openedRawExtensions`) and use it in both places.

7. **Nit (style): Doxygen briefs.** `class SidecarMoves` has a verb brief ("Finds the images…").
   CLAUDE.md asks for a noun form for classes, for example "/// @brief The images of a destination's
   folder whose sidecar name a new file would change.". `imagesIn` and `folders_` have no brief.
   The `canonical` comment in `ExportSettings.h` now breaks its last sentence as "…have one" / "///
   canonical form."; reflow it.

8. **Nit: files outside the step's list.** `src/cli/ExportCommand.cpp` (the new
   `DestinationMovesSidecar` wording, needed for `-Wswitch`) and `tests/test_Cli.cpp` (two tests
   moved to a second folder because of finding 2) are not in D3's file list. Both are justified,
   but the `test_Cli.cpp` edits change behaviour users can see and belong in the decision for
   finding 2. The new CLI wording has no test.

Not findings: case-insensitive stem matching is wider than `sidecarPath` (which probes exact lower
and upper case only). The plan asks for this, and it is harmless. `Exists` takes precedence over
`MovesSidecar`, which is right: an existing same-stem file has already moved the name. There are no
threading or lifetime concerns: `SidecarMoves` is local to one preflight call. `ExportPresetsJson.cpp`
needed no change, because `"dng"` goes through `parseImageFileFormat`.

Verdict: not ready. Fix 1, or at least document it and add a test. Get a decision on 2 before
L5/L6 build on it. 3 to 5 are small.

## D3 — DNG as an ordinary export; destinations that move a sidecar (round 1)

Second pass over the same uncommitted diff, after the fixes for the section above. Checked against
linear-dng-plan.md (Decisions, D3 as settled on 2026-12-21, Review resolution 4), ADR 064 §6,
ADR 062 and plan-steps-2.json. Earlier findings: 1 is fixed by `suggestedExportPath` and
`sidecarMovedBy` plus the dialog loop, and the header now says that explicit destinations are not
numbered. 2 was decided by the user (wide rule, ADR 064 §6). 3 is fixed (`pathKey`, case kept).
4 is fixed by the Make/Model/FNumber/BaselineExposure test. 5 is fixed (a rating on the CR2's
sidecar, the TIFF/JPEG rating, an explicit destination, a case-only RAW). 6 is fixed
(`rawimport::otherImageExtensions`, shared with `sidecarPath`). 7 is fixed. 8 has a CLI test now.
Settings, token, preset fixture and `NeedsRaw` match the plan.

1. **Medium: the single-photo dialog refuses to replace an existing file, which the core
   allows.** `MainWindow.cpp:3521` calls `sidecarMovedBy(path)` whether or not `path` exists.
   `preflightExports` checks `Exists` first and reports `MovesSidecar` only for a file that is not
   there (an existing same-stem file has already moved the name, so replacing it moves nothing).
   Example: `out/IMG_1.jpg` and `out/IMG_1.tif` both exist. The user exports the photo again as
   TIFF to `out/IMG_1.tif`. Qt's dialog asks to replace it, the user agrees, and the new warning
   then allows only "Choose Another Name" or Cancel. Before D3 this worked. The batch of one it
   would queue (explicit destination, `CollisionPolicy::Overwrite`) would also succeed. Fix:
   return nothing from `sidecarMovedBy` when the destination exists (as `symlink_status` sees it),
   and document that. Alternatively, skip the call in the dialog when the file exists. Add a case
   to "The helpers over the sidecar rule answer for one name".

2. **Low: after the warning, the re-suggested name drops the name the user typed.**
   `MainWindow.cpp:3537` suggests `suggestedExportPath(path.parent_path() / photo.path().filename())`.
   Someone who typed `Holiday.tif` (blocked by `Holiday.jpg`) is offered `IMG_1.tif`/`IMG_1_2.tif`
   instead of `Holiday_2.tif`. `suggestedExportPath(path, settings.format)` keeps their stem and
   folder, and it skips `path` itself.

3. **Low: the last-folder suggestion skips a name that only looks like the photograph.**
   `suggestedExportPath(lastFolder / photo.path().filename(), …)` treats
   `lastFolder/<photo name>` as the photograph itself. Re-exporting `IMG_1.jpg` as JPEG into a
   folder that already holds an earlier export `IMG_1.jpg` therefore suggests `IMG_1_2.jpg`. Before,
   it suggested replacing `IMG_1.jpg`, and Qt's replace prompt applied. This is harmless but a
   behaviour change. Options: take the "own" path as a separate argument, or compare with
   `isSameFile` against the real photograph.

4. **Low (tests): the new dialog loop is untested and has no test seam.** `exportPhotoImpl` calls
   `QFileDialog::getSaveFileName` and a modal `QMessageBox` directly. `ExportPrompts` covers only
   `exportShots`. Findings 1 to 3 live in that loop. A small `saveName` prompt (path in, path or
   cancel out) would make it testable. The core helpers are tested.

5. **Low (plan gap, not this step's promise): an orphaned `<stem>.xmp` is adopted.** The rule
   looks only at images. A new file whose stem matches a sidecar with no image (for example, the
   RAW was deleted in another tool and its `IMG_1.xmp` kept) opens with that sidecar's edits, on
   top of the edits already baked into a DNG or TIFF. ADR 064 §6 mentions adoption only as a
   consequence of an image's sidecar moving. Either document the gap or treat an existing
   `<stem>.xmp`/`.XMP` as in the way too. Ask before widening the rule again.

6. **Low: the rule ignores files written earlier in the same batch.** `SidecarMoves` lists each
   folder once, at preflight. Two explicit destinations `out/IMG_1.jpg` and `out/IMG_1.tif` in one
   batch both pass, and the second moves the first's (future) sidecar name. Numbered names of one
   format never collide by stem, so today only explicit-destination batches (later the hook's
   results, L6) can do this. Fix: feed accepted destinations back into `SidecarMoves` (add them to
   the folder's list), or document the limit.

7. **Nit (efficiency): `SidecarMoves::find` scans the whole folder for each candidate.** Numbering
   calls it once per candidate name, so the cost is items × images × tries. That is fine for
   normal folders. An index from stem key to images (for example a `std::multimap`) would make it
   O(log n) if large folders show up.

8. **Nit: placement of `otherImageExtensions`.** A list of non-RAW formats in `RawImport.h` under
   `rawimport::` is a slightly odd home. The brief explains why, so leaving it is fine.

Not findings: `Exists` before `MovesSidecar` in preflight and in `runExportBatch` is right.
`MovesSidecar` fails whatever `CollisionPolicy` says, which is right. The app batch numbers past
moved names, so it never sees `MovesSidecar`, and needs no new case. `optionsOf`'s extra
`format == Tiff` guard is redundant after `canonical`, but cheap. No threading or lifetime issues.
Include groups and quoting follow CLAUDE.md.

Verdict: ready once 1 is fixed. 2 and 3 are small and sit in the same loop. 5 and 6 are for the
plan.

## D3 — DNG as an ordinary export; destinations that move a sidecar (round 2)

Third pass over the same uncommitted diff (the section above is the second pass, although its
heading also says "round 1"). Checked against linear-dng-plan.md (Decisions, D3 as settled on
2026-12-21), ADR 064 §6, ADR 062 and plan-steps-2.json. Earlier findings: 1 is fixed.
`sidecarMovedBy` returns nothing for a destination that `symlink_status` finds, which is documented
in `ExportNaming.h` and tested ("An existing destination is replaced…"). 2 is fixed: the dialog
suggests `suggestedExportPath(path, …)`, so a typed `Holiday.tif` becomes `Holiday_2.tif`. 3, 4, 5
and 6 are still open (see below). Settings, token, preset fixture, `NeedsRaw`, EXIF/Make/Model and
`BaselineExposure` 0 match the step and are tested.

1. **Low: numbering and `suggestedExportPath` skip an existing name that preflight would let
   through as `Exists`.** The `avoid` callback in `preflightExports` (`ExportNaming.cpp:276`) and
   the loop in `suggestedExportPath` (`ExportNaming.cpp:388`) call `SidecarMoves::find` without the
   existence check that `sidecarMovedBy` and the explicit-destination path have. Example: a delivery
   folder written before D3 holds `IMG_1.jpg` and `IMG_1.tif`. A TIFF batch into it under Number
   with "Replace all" does not replace `IMG_1.tif`; it writes a new `IMG_1_2.tif`. The single-photo
   dialog likewise suggests `IMG_1_2.tif`, although `sidecarMovedBy(IMG_1.tif)` accepts that name.
   This loses no edits, and later runs are stable (`IMG_1_2.tif` is then `Exists`). It does make the
   two halves of the rule disagree, and the `suggestedExportPath` brief ("past a name that
   `sidecarMovedBy` answers for") is not quite what the code does. Fix: put the `not_found` check
   inside `SidecarMoves::find`, or in one private helper used by all three callers.

2. **Low (carried over from round 1 of this pass, finding 3): the last-folder suggestion still
   treats `lastFolder/<photo name>` as the photograph.** `MainWindow.cpp:3509` passes
   `lastFolder / photo.path().filename()` as the source, so `suggestedExportPath` skips that name as
   "own". Re-exporting `IMG_1.jpg` as JPEG into a folder holding an earlier `IMG_1.jpg` export
   suggests `IMG_1_2.jpg`. Before D3 it suggested replacing the earlier export. This is harmless.
   Fix: pass the folder and the photograph separately, or compare with `isSameFile` against
   `photo.path()`.

3. **Low (tests, carried over): the single-photo dialog loop has no test seam.**
   `exportPhotoImpl` still calls `QFileDialog::getSaveFileName` and a modal `QMessageBox` directly.
   The warn-and-resuggest loop, and findings 1 and 2, are reachable only by hand. A `saveName`
   prompt in `ExportPrompts`, like `existing`, would make it testable.

4. **Low (plan, carried over, not documented yet): an orphaned `<stem>.xmp` is adopted, and the
   rule ignores files written earlier in the same batch.** Neither gap appears in ADR 064 §6 or in
   the D3 note. Either record them as known limits there or fix them. Only explicit-destination
   batches (L6, the hook's results) can hit the second one. Ask before widening the rule.

5. **Nit: the helper test is in the wrong file.** "The helpers over the sidecar rule answer for one
   name" is tagged `[export][naming]` and tests `ExportNaming.h` functions, but it lives in
   `test_ExportBatch.cpp`. `tests/test_ExportNaming.cpp` exists. Move it there, together with
   `writeJpeg`/`touch`, or a shared fixture.

6. **Nit: same-batch cost, carried over.** `SidecarMoves::find` still scans the whole folder for
   each numbering candidate. This is fine at today's sizes.

Not findings: `Exists` > `MovesSidecar` in preflight and in `runExportBatch`, and `MovesSidecar`
failing whatever `CollisionPolicy` says, are both right. The app batch numbers past moved names, so
its preflight switch needs no new case. The CLI always uses Refuse, so "export to another folder" is
the right advice, and `--overwrite` still replaces an existing same-stem file (`Exists` wins). The
`otherImageExtensions` move keeps `sidecarPath` and the rule on one list. `numberedTargets`'s
`std::function` parameter is a small addition, not over-engineering. Includes, Doxygen briefs
(noun for `SidecarMoves`, verbs for functions) and the `arraw` namespace follow CLAUDE.md. There are
no threading or lifetime issues: `SidecarMoves` lives inside one call, and the dialog runs on the
GUI thread before the batch is queued.

Verdict: ready to commit. Finding 1 is a small fix worth doing now. 2 and 3 can wait for L6, which
reuses this loop. 4 is a docs line.

## D3 — DNG as an ordinary export; destinations that move a sidecar (round 3)

Fourth pass over the same uncommitted diff. Checked against linear-dng-plan.md (Decisions, D3 as
settled on 2026-12-21, "Known limits", Review resolution 4), ADR 064 §6, ADR 062 and
plan-steps-2.json. Earlier findings from round 2: 1 is fixed. `SidecarMoves::find` now does the
`symlink_status` check itself, so numbering, `suggestedExportPath` and `sidecarMovedBy` agree with
preflight's `Exists`. 4 is fixed, because the orphan `<stem>.xmp`, the same-batch limit and the
existing-destination case are now listed under "Known limits" in D3 and referenced from ADR 064
§6. 2, 3 and 5 are still open (see below). The settings (`canonical`, `validate`, `optionsOf`), the
`dng` token, the frozen `dng.json` fixture and its `[versions]` check, `NeedsRaw`, EXIF and
Make/Model, and `BaselineExposure` 0 all match the step, and all eight test names from the plan
exist. Moving `otherImageExtensions` into `RawImport.h` is a pure refactor of `sidecarPath`
(`replace_extension` adds the dot).

1. **Low (portability, tests): "A DNG beside a RAW whose extension differs only in case is
   numbered" only holds on case-sensitive file systems.** On Windows and on a default macOS volume,
   `IMG_1.dng` and the planted `IMG_1.Dng` are the same file. `SidecarMoves::find` sees that the
   destination exists and returns nothing. Numbering then picks `IMG_1.dng`, and the batch (default
   collision policy) reports it as an existing file instead of writing `IMG_1_2.dng`. The test will
   fail there. Windows is a stated target. Fix: guard the case with a case-sensitivity probe of the
   temp dir (or tag it `[linux]`), or assert the `Exists` outcome where the file system folds case.
   The code is right; only the expectation is platform-specific.

2. **Low (carried over from round 2, finding 2): the last-folder suggestion still treats
   `lastFolder/<photo name>` as the photograph.** `MainWindow.cpp:3509` passes
   `lastFolder / photo.path().filename()` as the source. Re-exporting `IMG_1.jpg` as JPEG into a
   folder that holds an earlier `IMG_1.jpg` export therefore suggests `IMG_1_2.jpg` instead of
   offering to replace it, as it did before D3. This is harmless. Fix: give `suggestedExportPath`
   the folder and the photograph as separate arguments, or compare with `isSameFile` against
   `photo.path()`.

3. **Low (timing-dependent outcome across queued app jobs).** The app names a batch on the GUI
   thread (`MainWindow.cpp:3713`, `DuplicateNames::Number`) and queues the items with explicit
   destinations. The worker preflights them again when the job runs. Example: queue a JPEG batch
   and then, before it finishes, a TIFF batch into the same folder. The TIFF job was named
   `IMG_1.tif` while `IMG_1.jpg` did not exist yet. When it runs, `IMG_1.jpg` is there, so every file
   fails with `DestinationMovesSidecar`. Had the user waited, the same action would have produced
   `IMG_1_2.tif`. No edits are lost, which is the rule's purpose, but the result depends on timing.
   Options: (a) document it next to the same-batch limit in "Known limits"; (b) let the worker
   renumber an item whose explicit destination was app-named (needs a flag on `ExportItem`, so
   probably not worth it now); (c) leave it.

4. **Low (tests, carried over): the single-photo dialog loop has no test seam.** `exportPhotoImpl`
   still calls `QFileDialog::getSaveFileName` and a modal `QMessageBox` directly. A `saveName`
   prompt in `ExportPrompts` would cover the warn-and-resuggest loop and finding 2. L6 reuses this
   loop, so it is a natural place to add one.

5. **Nit (carried over): the helper test is in the wrong file.** "The helpers over the sidecar rule
   answer for one name" and "An existing same-stem file is a collision, not a numbered name" test
   `ExportNaming.h` functions and are tagged `[export][naming]`, but they live in
   `test_ExportBatch.cpp`, not `tests/test_ExportNaming.cpp`.

6. **Nit: a directory listing on the GUI thread.** `preflightExports` and `suggestedExportPath` now
   list the destination folder once (cached per call) on the GUI thread. Before D3 they ran only
   per-item `symlink_status`. This is fine for local folders, but it may cause a short stall on a
   large network share. No action is needed unless it shows up.

Not findings: `Exists` > `MovesSidecar` in preflight and in `runExportBatch` is right, and
`MovesSidecar` failing whatever `CollisionPolicy` says is right. An error from `symlink_status`
counts as existing, as preflight already does. `dngCameraOf` falls back to a non-empty
`UniqueCameraModel` when capture metadata is off. `BaselineExposure` is read back as `float`, which
matches libtiff 4.7's field type (D1's −1.5/2.25 cases prove it). The CLI wording matches the
pattern of the other conflict messages. Include groups and quoting, Doxygen briefs and the `arraw`
namespace follow CLAUDE.md. There are no threading or lifetime issues: `SidecarMoves` lives inside
one call. The `std::function` parameter on `numberedTargets` is proportionate.

Verdict: ready to commit. Fix 1 before Windows/macOS CI runs the suite. 2 to 4 can go with L6. 5 and
6 are optional.

## L5 — CLI: linear formats (round 1)

Reviewed the uncommitted diff (`src/cli/ExportCommand.cpp`, `tests/test_Cli.cpp`,
`tests/CMakeLists.txt`) against linear-dng-plan.md (L5, Review resolution), ADR 064, ADR 062,
ADR 006 and the L5 entry in plan-steps-2.json. The L4 round 1, finding 1 requirement is met.
`buildArguments` now merges the preset and the flags into an `ExportSettings`, runs `canonical`
and `validate`, and only then takes `optionsOf`/`requestOf`/`selectionOf`. Flags no longer go
into `ExportOptions` (only `embedProfile` and the resize fields of the request do, as before).
All seven test names from the plan are there. The usage-error case is in `tests/CMakeLists.txt`
through the existing `ExpectExit.cmake` script. `ExportPresetCommand.cpp` needs no change because
`show` prints the preset JSON, which L4 already writes as `"encoding": "camera-linear"` and
`"bitDepth": 32`.

1. **Medium (docs, user-facing): the help text says the linear TIFF holds values "before white
   balance", which is wrong.** `ExportCommand.cpp:700`: "--encoding camera-linear writes a RAW's
   own linear values, before white balance, as a TIFF … --format dng writes them as a linear DNG".
   ADR 064 ("What linear means", "What a linear render applies") defines the linear buffer, and so
   the TIFF, as camera RGB times the white-balance multipliers, with the shot's white balance and
   Exposure applied. Only the DNG stores values before white balance, and it records
   `AsShotNeutral` so that a reader balances them again. A user who feeds the TIFF to a stacking
   tool and balances it again gets a double white balance. Fix: say "camera RGB, linear, white
   balanced, no colour matrix or tone". If the DNG needs a mention, say that a RAW reader develops
   it again with the same white balance.

2. **Low (behaviour/docs): the help text does not cover a DNG preset, and how a DNG preset meets
   flags is undecided.** The help says that a linear preset with "an --encoding other than
   camera-linear writes a developed image instead". With a DNG preset (or `--format dng`),
   `--encoding srgb` is a usage error ("a DNG is always camera-linear"). That is reasonable, but
   the sentence says the opposite. Also, a DNG preset with `--format tiff` gives a camera-linear
   16-bit TIFF, because `canonical` stored `linear = true` and the flag changes only the format.
   A user might expect a developed TIFF. This is untested and undocumented, and L6's dialog must
   behave the same way. Options: (a) keep it, document it in the help ("a DNG preset under
   --format tiff stays camera-linear") and add a test; (b) clear `linear` when `--format`
   replaces a DNG preset's format, so that linear goes with DNG only and a TIFF has to ask for it.
   (a) matches what `canonical` already does and is the smaller change.

3. **Low (behaviour change): some value errors move from a failed file (exit 1) to a usage error
   (exit 2), and one message does not name its flag.** `--bit-depth 16 --format jpeg` (the
   existing test was edited from `Failed` to `UsageError`), `--bit-depth 12`, and now
   `--quality 150` through `validate` are usage errors. This agrees with ADR 006 ("refused as a
   usage error, never clamped") and is an improvement. But it is a visible change that the step
   does not mention, and `--quality 150` reports "quality must be from 0 to 100", not
   `--quality`. No test covers the quality case. Fix: check `--quality` range next to `--sharpen`
   with a flag-worded message and add a test case; list the exit-code change for L7's ADR 006
   edit.

4. **Low (tests): some assertions are weak.**
   - "A linear preset with --encoding display-p3 writes a developed Display P3 file" checks only
     that the encoding is *some* `NamedEncoding`, so an sRGB file passes too. Check the embedded
     profile instead, for example with `QImage(...).colorSpace() == QColorSpace::DisplayP3` or by
     reading `TIFFTAG_ICCPROFILE`.
   - "export-preset show prints a linear preset" checks `ContainsSubstring("32")`, which any 32 in
     the JSON satisfies. Check `"bitDepth": 32` (and `"format": "tiff"`).
   - The help promises that a float TIFF "keeps values above 1", but nothing tests it. Export with
     `--exposure 1` (the neutral fixture is mid-grey or brighter) and assert that one sample is
     > 1.0f in the float TIFF and clips at 65535 in the 16-bit one.
   - No test covers the rule in the comment at `ExportCommand.cpp:940`, that a preset's leftovers
     are dropped while a flag's are an error. For example, a non-linear TIFF preset with
     sharpening 30 plus `--encoding camera-linear` should succeed and write an unsharpened linear
     TIFF.

5. **Nit (CLAUDE.md, Doxygen): `linearRaw()` has a noun brief.** "The RAW the linear export tests
   read." The function needs a verb brief, such as "Gives the path of the RAW the linear export
   tests read."

Not findings: the pre-`canonical` checks are not duplicates of `validate`. `canonical` would
silently force DNG to linear and drop a flag's 8 bits or sharpening, so the checks are needed
to make those flag errors. A preset's leftovers being dropped silently matches the existing
"16 bits under --format jpeg" rule. Defaults without a preset are unchanged:
`optionsOf`/`selectionOf` of a default `ExportSettings` equal the old `ExportOptions` and
`MetadataSelection` defaults. Exporting a DNG into its own folder cannot overwrite the source,
because preflight's `IsInput` catches it. A JPEG input fails its file with `NeedsRaw`
(`ExportBatch.cpp:206`), exits 1, and the RAW in the same batch is still written (tested). The
includes (`"TiffSupport.h"` quoted, in the repo-private group) follow CLAUDE.md. There are no
threading or lifetime issues, because everything is argument parsing on one thread.

Verdict: ready to commit after the help text is fixed (1). Do 2 to 4 now if cheap; otherwise 2 can
go with L6 and 3 with L7's ADR 006 edit.

## L5 — CLI: linear formats (round 2)

Re-reviewed the uncommitted diff (`src/cli/ExportCommand.cpp`, `tests/test_Cli.cpp`,
`tests/CMakeLists.txt`) against linear-dng-plan.md (L5, Review resolution), ADR 064, ADR 062 and
the L5 entry in plan-steps-2.json. Round 1 status: 1 fixed (the help now says white balance and
Exposure are applied, and that a RAW reader develops the DNG again). 2 fixed by option (a):
documented in the help and tested ("A DNG preset with --format tiff writes a camera-linear 16-bit
TIFF", which also checks that there is no ICC profile). 3 fixed: `--quality` is range-checked with
a flag-worded message and tested. 4 mostly fixed: the Display P3 test reads the ICC profile, the
`show` test checks `"bitDepth": 32`, and a float TIFF with `--exposure 1` is checked for a value
above 1. 5 fixed.

1. **Low (behaviour, undocumented): a float linear preset that leaves linear becomes 8 bits, while
   a 16-bit linear preset becomes 16 bits.** `canonical` stores `sixteenBit = !floatSamples` for a
   linear export, so a float preset is saved with `sixteenBit == false`. Under `--format png`, or
   `--encoding srgb` with its TIFF, `canonical` drops `linear` and `floatSamples`, and
   `optionsOf` writes an 8-bit file. The same preset at 16 bits writes a 16-bit file. This
   matters more now that the built-in hook presets use float frames by default, so the most
   common linear preset is the one that falls to 8 bits. Nothing tests or documents it. Options:
   (a) in `canonical`, set `sixteenBit = true` for every linear export (`optionsOf` ignores
   `sixteenBit` when linear, so only the "leaves linear" path changes; check that preset JSON
   still writes `bitDepth` 32 for float); (b) in `buildArguments`, when a preset was linear and
   the result is not, and `--bit-depth` was not given, keep 16 bits unless the format is JPEG;
   (c) keep it and say so in the help. (a) is a core change that L6 gets for free.

2. **Low (tests): two items from round 1, finding 4 are still open.**
   - The rule in the comment before the pre-`canonical` checks, that a preset's leftovers are
     dropped and a flag's are an error, is tested only for "16 bits under --format jpeg". There is
     no linear case. Add, for example, a non-linear 8-bit TIFF preset with sharpening 30 plus
     `--encoding camera-linear`. It should succeed and write a 16-bit TIFF with no profile.
   - Only the float half of the clipping claim is tested. The help says only float "keeps values
     above 1", and the plan's risk section says 16 bits clips. Exporting the same
     `--exposure 1` at 16 bits and checking that some sample is 65535 (or 1.0 after load) would
     pin the contrast. This is optional.

3. **Nit (tests): the success check in "--bit-depth 8 and --sharpen are usage errors with a linear
   export" runs once per `GENERATE` value.** It exports the same accepted command four times.
   Move it into its own `SECTION` or test case, or out of the generated part. In the same test,
   the `if (arguments.front() == "--format") command.clear();` switch is harder to read than
   generating the full argument lists, as the next test case does.

4. **Nit (help text): the new paragraph is dense.** It has ten lines of rules in the middle of the
   preset paragraph. Consider a separate "Linear exports:" paragraph. This is cosmetic.

Not findings: the merge order (defaults, preset, flags, then the flag checks, `canonical` and
`validate`) is correct, and no flag reaches `ExportOptions` directly. `embedProfile` and the resize
fields of the request are set afterwards as before, and they do not conflict with linear.
`--bit-depth 32` with `--format dng`, `--encoding camera-linear` without TIFF or DNG, and
`--encoding srgb` with DNG all fail before any file is written, and are tested. The
`ExpectExit` case checks exit 2 and the `camera-linear` wording. Includes follow CLAUDE.md:
`"TiffSupport.h"` is in the repo-private group and `<QColorSpace>` is in the Qt group. All new
helpers have verb briefs. There are no threading or lifetime issues, because this is parsing on
one thread. The help's "a JPEG or other non-RAW input fails its file" is accurate: `loadImage`
does not produce `CameraNative` for a TIFF, and `readLinearTiff` is only a hook API. The size is
about 370 lines including tests, in line with the plan's "about 300".

Verdict: ready to commit. 1 should be decided before L6, because the dialog shows the same
preset-to-format transition. 2 to 4 are cheap follow-ups.

## L6 — App: linear formats in the export dialog (round 1)

Reviewed the uncommitted diff (`src/app/ui/ExportDialog.{h,cpp}`, `src/app/AppSettings.cpp`,
`tests/test_ExportDialog.cpp`, `tests/test_AppSettings.cpp`) against linear-dng-plan.md (L6, D3,
Review resolution), ADR 064 (section 6), ADR 062 and the L6 entry in plan-steps-2.json.

1. **High (correctness): a linear export from the dialog fails every file when the sharpening
   spin is not 0.** `updateEnabled` only disables `sharpenGroup_`. `settings()` still returns
   `.sharpening = sharpenSpin_->value()` with `linear == true`. Neither `MainWindow` (single,
   `exportSpecOf(settings)` at MainWindow.cpp:3559, or batch at :3772) nor `exportSpecOf` runs
   `canonical`, so `optionsOf` passes the sharpening on. `validateLinearExportOptions`
   (ImageExport.cpp:133) then throws "A camera-native image cannot be sharpened". Scenario: choose
   the built-in "Web 2048 px" preset (sharpening 30), switch Format to "DNG (linear)" (or the
   colour to "Camera (linear)" with TIFF), press OK. Every file fails. The tooltip says no
   sharpening is applied. The new tests pass only because they all start with sharpening 0, and
   the one `validate(settings)` check does not catch it because `validate` allows sharpening with
   linear. Options:
   (a) `settings()` returns `canonical(...)`. This is the simplest fix, and `modified()` and the
   presets already compare canonical forms. The cost is that the stored sharpening becomes 0 after
   one linear export. `restoreExportSettings` already does this, so nothing changes there.
   (b) Zero the field only when linear in `settings()`, and keep the spin's value for a later
   developed export.
   (c) Also make `exportSpecOf` (core) canonicalise, or have `validate` reject sharpening with
   linear, so that no other caller (Python in L7) can hit this.
   I recommend (a) or (b) plus (c). Add a test: preset with sharpening 30, then DNG, then
   `optionsOf(dialog.settings()).sharpening == 0`, or a batch of one that is written.

2. **Medium (correctness): after a profile change, the "(modified)" mark and the Update action
   use the depth from before `updateEnabled` corrects it.** `profileBox_` connects `changed`
   (`refreshPresetState`) before `updateEnabled`. `updateEnabled` then moves the depth under a
   `QSignalBlocker`, so the refresh does not run again. For format changes the order is right:
   `updateEnabled` is connected first, at line 224. Scenario: choose a custom preset that is a 16-bit
   sRGB TIFF, then choose Camera (linear), then 32-bit float, then sRGB again. The refresh sees
   sRGB with float, which `canonical` turns into 8 bits, so the dialog marks the preset as
   "(modified)" and enables Update. The controls then show 16-bit, which equals the preset. The
   opposite case is an 8-bit sRGB TIFF preset after linear: the box shows 16-bit (modified), but
   the dialog reports it as unmodified, and Update is disabled. Options: (a) connect the profile's
   `updateEnabled` before `changed`, as the format box does; (b) call `refreshPresetState()` at
   the end of `updateEnabled`; (c) one slot per control that does both, in that order. Add a test
   for this sequence. The comment in `updateEnabled` ("The signals that follow only call this
   again, to no change") is wrong with the blockers in place. Reword it to say why the blockers
   are there.

3. **Low (robustness): `apply()` now trusts that its input is canonical.** The old code wrote
   `sixteenBit && format != Jpeg`. The new code calls `updateEnabled()` and then sets
   `depthBox_->setCurrentIndex(depthOf(settings))` without correcting the result. A JPEG with
   `sixteenBit`, or a linear TIFF with neither 16-bit nor float, would show 16-bit for a JPEG, or 8-bit
   (a disabled item) for a linear TIFF. Today every caller passes canonical settings: presets are
   canonicalised on read and save, and `restoreExportSettings` is now canonical. The constructor
   is safe because it calls `updateEnabled` after setting the depth. The final `updateEnabled()`
   in `apply` does not fix the depth either, because the depth is not an input to it. Option: set
   the depth before the middle `updateEnabled()`, or pass `canonical(settings)` into `apply`.
   This is a cheap fix.

4. **Low (UX, documented by the test but not the plan): choosing DNG overwrites the colour and
   depth for good.** Adobe RGB 8-bit TIFF, then DNG, then TIFF gives a 16-bit camera-linear TIFF,
   not the Adobe RGB 8-bit TIFF the user had. The test "Back to a TIFF: ... still linear until
   changed" makes this deliberate. The plan says only "forced for DNG". Options: (a) keep it; (b)
   remember the colour and depth from before DNG forced them, and restore them when the format
   leaves DNG. (b) costs about 10 lines and is what "forced" usually means in a dialog. A similar
   but smaller case: from DNG to JPEG or PNG the colour goes to sRGB (index 0), not to the last
   developed encoding.

5. **Low (behaviour): a sharpening value is not remembered across a linear export.** The
   dialog saves the raw value, for example a linear TIFF with sharpening 30.
   `restoreExportSettings` now returns `canonical`, which sets it to 0. The next developed export
   therefore starts at 0. Item 1 option (a) has the same effect. If keeping the value matters,
   use 1(b) and canonicalise only the fields that are invalid on restore. Otherwise, accept it.

6. **Low (scope gap, not required by the plan): the dialog offers DNG and Camera (linear) for a
   photograph that is not a RAW.** For a JPEG, the single-photo export goes through the file
   dialog and then fails with `NeedsRaw`. The dialog has no input that says whether the source is
   a RAW. Options: (a) leave it, because the batch reports the problem clearly; (b) pass a
   "sources are RAW" flag (all, some or none) and disable the linear items with a tooltip, in line
   with "disabled controls say why". Record this as a follow-up if (a) is chosen.

7. **Nit (tests).**
   - The second and third test cases dereference `boxWith(...)` results without a `REQUIRE`.
     Only the first test checks for null.
   - Nothing covers items 1 or 2. Nothing checks that switching PNG or TIFF linear to JPEG and
     back keeps a valid 16-bit choice.
   - `test_AppSettings` compares `canonical(restore) == canonical(frames)`. Because `restore` is
     now canonical itself, `restore == canonical(frames)` would also check the new behaviour.

8. **Nit (Doxygen).** `/// Positions of the items of the depth box.` documents only `depth8`.
   `depth16` and `depthFloat` have no brief. Use `///<` trailing briefs, or one brief per
   constant. The brief of `setItemEnabled` and the other new briefs follow the verb-form rule.

Not findings: the format range 0 to 3 in `restoreExportSettings` matches `ImageFileFormat::Dng == 3`.
`linearProfile` follows `std::size(encodings)`. `setItemEnabled` with a tooltip on the item is the
same pattern the preset box uses. `settings()` writes the placeholder sRGB when linear, as
`canonical` does. D3's sidecar helper (`suggestedExportPath` / `sidecarMovedBy`) is already used
by `MainWindow` for every format, DNG included, so L6 needs nothing more for "DNG beside its RAW".
The includes follow CLAUDE.md: `<QStandardItemModel>` is in the Qt group in both files. There are
no threading or lifetime issues, because all of this runs on the GUI thread. L5 round 2,
finding 1 (a float preset falls to 8 bits when it leaves linear) does not affect the dialog: its
`updateEnabled` moves float to 16-bit. The core rule is still open for the CLI and presets. The
size is about 260 lines, under the plan's "about 350".

Verdict: not ready. Fix item 1 before committing: as the dialog stands, any linear export after a
sharpened preset fails. Fix item 2 with it, because it is small. Items 3 to 8 are optional or cheap.

## L6 — App: linear formats in the export dialog (round 2)

Reviewed the uncommitted diff again (`src/app/ui/ExportDialog.{h,cpp}`, `src/app/AppSettings.cpp`,
`tests/test_ExportDialog.cpp`, `tests/test_AppSettings.cpp`) against linear-dng-plan.md (L6, Review
resolution), ADR 064, ADR 062, the L6 entry in plan-steps-2.json and round 1 above.

Round 1 status:
- Item 1 (sharpening fails a linear export): **fixed**, with option (a). `settings()` returns
  `canonical(...)`. The new test "A linear or DNG choice drops the sharpening, so the settings
  validate" starts at sharpening 30 and checks `optionsOf(dialog.settings()).sharpening == 0` for
  both DNG and a linear TIFF.
- Item 2 (the preset state used the depth from before the fix-up): **fixed**, with option (a).
  The profile box's `updateEnabled` is now connected before `changed`, as the format and size
  boxes are. The comment now explains the blockers. The new test "Changing the colour profile does
  not mark a matching preset modified" runs the round 1 sequence and would fail with the old order.
- Item 3 (`apply` trusts its input): **fixed**. `apply` now works on `canonical(settings)`.
- Item 8 (Doxygen on the depth constants): **fixed**. Each constant has its own brief.
- Item 7: **partly fixed**. Every test now `REQUIRE`s its boxes. `test_AppSettings` still compares
  `canonical(restore)`, not `restore`, so it does not check that restore itself is canonical. The
  "odd JPEG" case checks it indirectly.
- Items 4, 5 and 6: **not addressed** (see 1 to 3 below).

Findings, most severe first:

1. **Low (behaviour, now a consequence of the round 1 fix): a linear export forgets the sharpening
   for the next developed export.** `settings()` is canonical, so `MainWindow` (single export at
   MainWindow.cpp:3498-3499, batch at :3674/:3683) stores sharpening 0 after any DNG or linear TIFF
   export. The next time the dialog opens, a developed JPEG starts at 0, not at the 30 the user
   had. Inside one dialog session the disabled spin keeps 30, so going back to sRGB restores it.
   Only the stored value is lost. Round 1 accepted this as the cost of option (a). It is not
   written down anywhere: no test covers it, and the plan does not mention it. Options: (a) accept it and record it in the
   plan or ADR 064; (b) in the dialog only, return the raw spin value for `saveExportSettings` and
   the canonical value for the export (two accessors), so the stored sharpening survives (about
   10 lines); (c) store the sharpening in `saveExportSettings` from the spin, not from settings.
   I recommend (a) unless the user cares.

2. **Low (UX, carried from round 1 item 4): choosing DNG overwrites the colour and depth for good.**
   Adobe RGB 8-bit TIFF, then DNG, then TIFF still gives a 16-bit camera-linear TIFF. DNG, then
   JPEG gives sRGB, not the last developed encoding. The test comment "still linear until changed"
   makes this deliberate. Neither the plan nor the commit text says so. Options: keep it and say so
   in the commit, or remember the pre-DNG colour and depth (about 10 lines).

3. **Low (scope gap, carried from round 1 item 6): DNG and Camera (linear) are offered for a source
   that is not a RAW.** The export then fails per file with `NeedsRaw`. This is acceptable for L6
   because the plan does not ask for it. Record it as a follow-up, for example a "sources are RAW"
   flag that disables the linear items with a tooltip, in line with "disabled controls say why".

4. **Low (defence in depth, carried from round 1 item 1(c)): core `validate` still accepts
   sharpening with `linear`, and `exportSpecOf` does not canonicalise.** The dialog, the CLI
   (ExportCommand.cpp:996) and presets (ExportPresetsJson) are now safe. Two callers are not:
   `MainWindow`'s `given` path, which takes preset settings that are already canonical, and the
   Python binding in L7 (`ExportSettings(linear=True, sharpening=30)` passed straight to the batch).
   For those, the batch still fails late, in `validateLinearExportOptions`. Not L6's to fix. Note
   it for L7: either `validate` rejects it, or `exportSpecOf` canonicalises.

5. **Nit (includes): `std::size` is used (ExportDialog.cpp:41) without `<iterator>`.** It compiles
   because a Qt or std header includes it transitively. CLAUDE.md asks for the standard library to
   be used properly. Add `<iterator>` to the std group.

6. **Nit (tests): nothing checks that the three new tooltips on disabled boxes (format DNG, depth
   for JPEG) clear again.** For example, `depth->toolTip().isEmpty()` after going back from DNG to
   TIFF. The code clears them (`QString()`), so this only guards against a regression.

Not findings: the connection order (updateEnabled before `changed` for format, size and profile)
is now consistent. The depth box needs no `updateEnabled` because the depth is not an input to it.
`setCurrentIndex` on a disabled item is programmatic and allowed. Qt skips disabled items for keys
and the wheel. `apply` passes each step through `updateEnabled`, so applying Frames from a JPEG
state, or a JPEG from DNG, ends on the preset's choices (covered by "A linear preset applied to the
dialog shows its choices"). `restoreExportSettings` accepts format 3 and canonicalises (tested with
a hand-edited float JPEG). Includes, the `arraw::app` namespace and the Doxygen briefs follow
CLAUDE.md, apart from item 5. There are no threading or lifetime concerns, because everything
runs on the GUI thread and the dialog owns all widgets. The size is about 330 lines of code and
tests, within the plan's "about 350". There is no over-engineering: `setItemEnabled` is the only
helper, and it is used six times.

Verdict: ready to commit. Item 1 needs a decision recorded (a one-line note is enough). Items 2 and
3 should be recorded as follow-ups. Items 4 to 6 are optional.

## L7 — Python and docs for linear formats (round 1)

Scope: `git diff HEAD` (BindPhoto.cpp, BindExport.cpp, `arraw/__init__.py`, `_arraw.pyi`, README,
ADR 006, ADR 064, desired-features.md, external-tools-plan.md) and the new
`tests/python/test_linear.py`. No correctness bug in the bindings: `rendering` reaches
`RenderRequest` on both `develop` overloads, `Rendering` is exported, `ImageFileFormat.DNG` and the
two `ExportSettings` fields are bound, and `save` relies on `exportImage`'s existing checks. CLI
wording in README and ADR 006 matches `ExportCommand.cpp` (lines 950-991).

1. **Test does not test what its name says** (`test_float_tiff_keeps_values_above_one`). It only
   checks size and `float32` dtype; no sample above 1 is ever produced or asserted (default state,
   exposure 0). A float TIFF writer that clamped to [0, 1] would pass. Fix: develop with a
   `DevelopState` whose Exposure is +2 (or so) and assert `back.pixels.max() > 1.0`, ideally also
   that a 16-bit save of the same image tops out at 1.

2. **`save` of a linear render fails with the defaults.** `bit_depth` defaults to 8, and
   `exportImage` refuses 8 for every camera-native image, so `arraw.save(linear, "x.dng")` and
   `arraw.save(linear, "x.tif")` raise ValueError ("A DNG is exported with 16 bits"). Every test
   passes `bit_depth=16` explicitly, hiding it. Options: (a) `bit_depth: int | None = None` meaning
   "the format's default" (8 developed, 16 camera-native); (b) keep the default and say plainly in
   the docstring that a camera-native image needs `bit_depth=16` or `32`; (c) add a test that pins
   whichever behaviour is chosen. (a) is the friendlier API; (b) is the smallest change.

3. **Python has no way to turn linear `ExportSettings` into a render and a save.** The binding
   offers `develop_size` but nothing for the rendering or the bit depth, so a script that honours a
   preset must re-derive `requestOf`/`optionsOf` by hand (`rendering = LINEAR_CAMERA if
   settings.linear`, `bit_depth = 32 if float_samples else 16`, sharpening 0). Options: a
   `develop_rendering` property next to `develop_size`, a `save_bit_depth` property, or binding
   `requestOf`/`optionsOf` outright. Not in the step text, so a nit unless the scripting goal wants
   presets to drive exports.

4. **Stale docstrings on `ExportSettings.canonical` and `validate`** (BindExport.cpp, and so the
   stub). `canonical` still lists only width/height/enlarging and JPEG's 16 bits; it now also makes
   a DNG linear, drops sharpening and float where they do not apply (the new test asserts exactly
   that). `validate` still lists only quality, sharpening and the box; it now also refuses linear
   outside TIFF/DNG, DNG without linear or with float, and float without linear.

5. **Missing negative tests for `save` of a camera-native image**: JPEG/PNG refused, `sharpening`
   refused, `bit_depth=32` with DNG refused, and DNG + `float_samples` failing `validate`. The C++
   suite covers most of these; one parametrised Python test would pin the ValueError mapping that
   the docstring promises.

6. **"Same camera" is checked only through EXIF Make/Model**, which comes from the exiv2 embedding
   of `metadata_from`, not from the DNG's colour tags. A wrong `ColorMatrix1` or
   `UniqueCameraModel` would still pass. `CameraNative` is opaque but has `==`; strict equality is
   probably too tight after SRATIONAL rounding, so leave the matrix to D2's C++ test and either
   rename the Python test or note that it checks the camera's name only.

7. **desired-features.md understates what a linear export applies**: "white balance and exposure
   applied and nothing else", but the render also applies noise reduction, lens corrections, spots,
   orientation, rotation, crop and size (plan, "What a linear render applies"; the `Rendering`
   docstring says it correctly). Suggest "white balance, exposure, lens corrections, noise reduction
   and the crop applied; no look, tone or colour".

8. Nits: clang-format left odd string splits in the docstrings (`"values, " "as TIFF..."`,
   `"given. " "A camera-native..."`, `"photograph's " "own lens..."`); rejoin the literals so they
   reflow. The `SettingScope` docstring change in `_arraw.pyi` is stub-generator churn unrelated to
   L7; harmless if the regenerated stub is what CMake produces.

No CLAUDE.md violations in the C++ changed (no new includes; the new `@param rendering` brief is
fine). No threading or lifetime concerns: `rendering` is a value captured before `withoutGil`.

## L7 — Python and docs for linear formats (round 2)

Scope: the same `git diff HEAD` plus `tests/python/test_linear.py`, re-read against round 1, the
L7 entry of linear-dng-plan.md, ADR 064 and the code the docstrings describe
(`ExportSettings.cpp` `canonical`/`validate`/`requestOf`/`optionsOf`, `ImageExport.cpp`
`validateLinearExportOptions`, `ExportCommand.cpp` 950-991).

Round 1 resolved: item 1 (the float test now develops at Exposure +2 and asserts `max() > 1`, and
that the 16-bit file clips), item 2 (option b: the `save` docstring says 8 bits is refused and
`test_camera_native_save_needs_an_explicit_bit_depth` pins it), item 4 (the `canonical` and
`validate` docstrings now match `ExportSettings.cpp` line by line), item 5 (parametrised refusal
test for JPEG, PNG, sharpening and a 32-bit DNG, plus `test_inconsistent_linear_settings_are_refused`),
item 6 (a comment points to D2 for the matrix), item 7 (desired-features lists what is applied).

No correctness bug, no behaviour change outside the step, no threading or lifetime issue
(`rendering` is a value resolved before `withoutGil`), no CLAUDE.md violation (no new includes;
the `@param rendering` brief is fine). Remaining items, most severe first, all minor:

1. **A linear preset still cannot drive a Python export, and fails silently, not loudly**
   (round 1 item 3, still open). `ExportSettings` documents `develop_size` as the bridge to
   `develop`, but nothing gives the rendering or the bit depth. A script that follows that
   docstring with a linear TIFF preset calls `develop(photo, size=s.develop_size)` (Developed) and
   `save(..., format=s.format, bit_depth=16 if s.sixteen_bit else 8)` and gets a *developed* sRGB
   TIFF with no error. Options: (a) a `develop_rendering` property (and a `save_bit_depth`, or one
   `save_options()` returning the keywords) next to `develop_size`; (b) one sentence in the
   `ExportSettings` docstring: "when `linear`, develop with `Rendering.LINEAR_CAMERA` and save with
   `bit_depth` 32 if `float_samples` else 16"; (c) leave it for the scripting step. (b) costs one
   line now.

2. **`save` cannot set a DNG's `BaselineExposure`.** `ExportOptions::baselineExposure` exists (the
   hook's B-steps use it) but the binding builds `ExportOptions` without it, so Python always
   writes 0. Not in the L7 text; record it as a follow-up or add a `baseline_exposure: float = 0.0`
   keyword (ignored for other formats, as in C++).

3. **ADR 006's note lists the usage errors incompletely.** It names `--bit-depth 8`/`--sharpen`
   with linear, `--bit-depth 32` without a linear TIFF and a non-linear encoding with `--format
   dng`, but not `--encoding camera-linear` with `--format jpeg` or `png`, which is also exit 2
   (`ExportCommand.cpp:956-958`). Add it to the list.

4. **The 16-bit half of `test_float_tiff_keeps_values_above_one` is weak when the reader returns
   floats**: `clipped.max() <= 1.0` holds for any normalised float buffer, clipped or not. If
   `load` of a 16-bit TIFF returns `uint16` (the likely case) the `== 65535` branch is the real
   check; assert the dtype instead of branching on it so the test cannot pass on the weak branch.

5. Nits: two literal splits clang-format left behind and did not rejoin: `"metadata groups "` /
   `"(\`capture_info\`, ..."` in `BindExport.cpp`, and `"(Photo.lens_correction), looked "` /
   `"up in ..."` in `BindPhoto.cpp`; rejoin and let `just format` reflow. `ExportSettings(format=DNG)`
   fails `validate()` until `linear=True` or `canonical()`; the docstrings say so and a test pins
   it, so no change is needed unless the friendlier "DNG implies linear in the constructor" is
   wanted.

Verdict: ready to commit. Item 1 (b) and item 3 are one-line doc fixes worth doing now; item 2 is a
follow-up; 4 and 5 are optional.
