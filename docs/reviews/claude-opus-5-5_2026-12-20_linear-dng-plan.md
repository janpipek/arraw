# Review: the 2026-12-20 re-plan (linear DNG plan, hook plan, ADR 063 revised, ADR 064 draft)

Scope: `docs/ideas/linear-dng-plan.md` (new), `docs/ideas/external-tools-hook-plan.md` and
`docs/ideas/external-tools-plan.md` (revised, uncommitted), `docs/adr/063-…` (revised) and
`docs/adr/064-…` (new draft). Checked against the user's decisions of 2026-12-20, the round-1 review
(`claude-opus-5-5_2026-12-19_external-tools-hook-implementation.md`) and the code on `external-tools`
at `1bf0b37`. Docs only; no production code was changed.

## Verdict

The re-plan follows the user's decisions: the linear round trip (L1 to L7, D0 to D3) runs before B4;
the four frame modes are defined, including ignore settings for RAW and non-RAW and apply settings
using the active state; exposure is matched by capture EV and frames without metadata fail
preflight; the built-in presets are linear only and return a linear DNG. The decider's nine points
are all applied in ADR 063 (§§1, 4 to 8, consequences, fronts). The DNG matrix derivation is correct
for LibRaw. Step order and ids are consistent across the three documents.

One claim is wrong, and it matters for colour: "what was clipped stays clipped and the clip signal
still finds it" (finding 1). Several tool assumptions need pinning or rewording (findings 2 and 3).
Two of the remaining findings are design gaps (4 and 5). The rest are small.

## Verified against the code

- The decode: `output_color` camera, `use_camera_wb`, `highlight = 0`, `adjust_maximum_thr = 0`
  (`RawImport.cpp:130`–`:187`). So no content-dependent white level spoils the DNG re-read.
- `cameraColour` (`RawImport.cpp:206`–`:224`): `toWorking = srgbToWorking × rgb_cam`,
  `daylightScale = pre_mul` read before `scale_colors`, and the multipliers normalised **by green**.
- **Matrix derivation.** LibRaw's `cam_xyz_coeff` computes `cam_rgb = cam_xyz × xyz_rgb`, divides each
  row by its sum (`pre_mul = 1/sum`) and inverts. So `ColorMatrix1 = diag(1/d) × R⁻¹ × xyz_rgb⁻¹`
  reads back `pre_mul = d` exactly (the row sums of `R⁻¹` are 1) and `rgb_cam = R`. The overall scale
  of the matrix does not matter to LibRaw or to Adobe (which normalises it). For a DNG, LibRaw/dcraw
  puts the result in `cmatrix` and copies it into `rgb_cam` at `dng_skip`. That sets `raw_color = 0`,
  so `adobe_coeff` (the camera table) is not called. This holds only while `use_camera_matrix` is
  non-zero, which is LibRaw's default (finding 11).
- `exportImage` refuses camera-native buffers today (`EncodedForOutput.cpp:215`–`:221`). Choosing
  the writer by the image's encoding therefore changes no existing behaviour.
- `embedMetadata` calls `readMetadata()` on the output before it adds the capture group
  (`MetadataEmbedding.cpp:286`–`:292`), so the DNG's own IFD0 tags are kept. Whether exiv2 rewrites the
  file correctly is still D2's risk, as the plan says.
- `whiteBalanceDelta` returns green 1 (`ColorSettings.cpp:24`–`:47`), so `linearEncodingOf`'s
  `withGreenAtOne` is a no-op for green.
- `ExportOptions::bitDepth`, `ImageFileFormat {Jpeg, Png, Tiff}`, `ExportSettings::sixteenBit`,
  `PreflightState`, `ExportProblem` and `ExportSpec::{useSidecars, snapshot, filter, edit}` are as the
  plans describe. `copiedSettingsOf` carries NoiseReduction, Demosaic and Lens, and `ExifInfo` has the
  exposure triple.
- `tools/ci/install-deps.sh` installs `hugin-tools enblend enfuse` and `libtiff6`, but not
  `libtiff-dev`. That is correct as the plans state it.

## Findings, most severe first

1. **High: the clip-preservation claim (ADR 064 §3, plan "The DNG", D2 test) is false whenever the
   linear render's gains are not 1.** In ADR 061 the clip signal is `smoothstep(0.5, 0.99, min(rgb))`
   of the source as it enters the chain, and 1 means "LibRaw clipped here". A decoded clipped channel
   is 1. The linear render multiplies it by `D_c × g` (the white-balance delta and the Exposure gain).
   The DNG stores `P/A′`, and the re-decode gives back exactly `P`. So a blown pixel comes back at
   `D_c·g`, not 1:
   - **Hook results.** Every frame brighter than the darkest has `g = 2^(B_min−B_i) < 1`. Every frame
     whose as-shot balance differs from the reference's (any auto-WB series) has `D ≠ 1`. After the
     result's `+h` Exposure, a blown sky from those frames reaches the shoulder below the clip band.
     It renders light grey with a cast (the ADR 061 problem) wherever no darker frame covers it.
   - **Ordinary DNG export** with a negative Exposure, or a custom WB whose delta is below 1 on a
     channel, loses the clip signal on reopening. Blown areas that were white in arraw come back grey
     or tinted.

   Options:
   - (a) In the linear render, neutralise clipped pixels: where the source's `s > 0`, blend
     the camera×WB values toward equal channels (for example `max`) before the gains, so the merge at
     least carries no cast;
   - (b) also keep the clip in the DNG only when `D·g = 1` and document the loss otherwise;
   - (c) state the limitation in ADR 063 and ADR 064 and accept it for now.

   In every case, correct the ADR 064 §3 text, and restrict D2's "Clipped highlights stay clipped"
   test to As Shot WB and Exposure 0. Add a test for the non-unity case with the chosen behaviour.
   Colour-delicate (Opus, L1 or D1).

2. **Medium: the blend colour space and nona's output mode are not pinned, and linearity depends on
   them.** Both are uncertain from memory. From the enblend/enfuse 4.2 manuals as I know them:
   `--blend-colorspace=identity|cielab|cieluv|ciecam`, with CIECAM02 the default for integer images
   and identity for float. An untagged 16-bit linear frame would then be blended as if sRGB-encoded.
   That is non-linear at seams and in pyramid levels, and it is exactly the `linearDepth: 16`
   fallback. Options:
   - add `--blend-colorspace=identity` to both built-in templates. It must be confirmed in B11; older
     enblend (4.0) lacks the option;
   - add a B11 case "enblend/enfuse blend 16-bit linear frames linearly".

   Similarly, `nona` in LDR mode applies the output response (EMoR) and clips. Linear output needs
   HDR output (`nona -r hdr` or the p-line's `R1`; again unverified). The B11 test "nona keeps values"
   catches this, but the fallbacks list should name it. Update the hook plan's "Real tools on linear
   data" and ADR 063 §4.

3. **Medium: the B11 test "every focus-stack pixel equals one frame's value" will fail, and the
   proposal's reasoning about `--hard-mask` is off.** `--hard-mask` makes the masks binary at the
   finest pyramid level only. Coarser levels still blend the frames, so result pixels are mixtures
   that are close to, but not equal to, one frame's value. Linearity of the result comes from linear
   (identity) blending (finding 2), not from the hard mask. Options:
   - reword external-tools-plan.md step 4 ("mostly picks each pixel from one frame, so the result
     stays linear") and the hook plan;
   - change the test to "in flat regions the result equals the frames' common value within 1 %" plus
     the ≥ 90 % band test.

4. **Medium: `PairsWithRaw` is too narrow. A DNG destination beside a same-stem JPEG, PNG or TIFF also
   breaks sidecars.** By `sidecarPath` (`Sidecar.h:192`), a lone `IMG_1234.JPG` owns `IMG_1234.xmp`.
   Add `IMG_1234.dng` (a RAW) and the JPEG moves to `IMG_1234.JPG.xmp`, losing its settings. The DNG
   keeps `<stem>.xmp`, so it **adopts the JPEG's settings**. `groupShots` also makes the two one shot.
   Options:
   - (a) widen the state to `PairsWithImage`: any image of that stem in the folder;
   - (b) keep the name and document it.

   (a) is a one-line change in D3. The same applies to the hook result, which already avoids every
   used stem. Name it in ADR 064 §6.

5. **Medium: LibRaw normalises the applied multipliers by their minimum, arraw by green, and the DNG
   writer relies on them being equal.** With `highlight = 0`, `scale_colors` uses `dmax = dmin`, so the
   gains really applied are `cam_mul / min(cam_mul)`. The writer stores `v / A′` and writes
   `AsShotNeutral = 1/A′`, which is green-normalised. If any channel of `A′` is below 1 (a very warm
   custom WB, or a camera whose green multiplier is not the smallest), two things go wrong:
   - stored values can exceed 1 and are clamped, which loses data;
   - the re-decode is brighter by `1/min(A′)`.

   Fix in D1: store `v × min(A′) / A′` (never above `v`) with the same `AsShotNeutral`. D2 then needs
   a case with a red multiplier below green. A note is also due in ADR 064: the source decode has the
   same scalar mismatch today, harmless only because green is the minimum for normal cameras.

6. **Medium: B7a is over the ~600-line budget for one Sonnet step.** It has 17 tests, and they include
   cross-file-system moves, a placement race seam, the free-space check, device release, progress and
   cancel. Split it:
   - B7a: validate, workdir, hand over, steps, `{output}`, cleanup, progress;
   - B7c, new: `placeResult` (free stem incl. sidecars, the no-replace move, the hidden cross-FS
     copy), as a private helper with its own seams and tests, about 300 lines.

   B4 (550) and B10 (600) are at the limit but cohesive.

7. **Low to medium: the result DNG's EXIF exposure contradicts its pixel level.** The result carries
   the reference's triple, but its data sit at the darkest frame's capture, with the difference in the
   sidecar and in `BaselineExposure`. A result used as a frame of another merge (a panorama of focus
   stacks) is then mis-matched by `h`. Options:
   - write the common (darkest) triple into the result, with `BaselineExposure = E_ref + h` as now;
   - or have preflight refuse frames that carry `arraw:derivedBy`, or subtract their sidecar
     Exposure.

   Decide in B0, and test in B7b.

8. **Low: quantisation of the darkest-level DNG.** The result is 16-bit integer at the darkest
   capture and is developed `+h` (up to 5 EV). Regions from the brightest frames then use only
   `16 − h` bits linear (11 bits at 5 EV), which is comparable to pushing a 12-bit raw by 5 stops.
   Acceptable, but say so in ADR 063's consequences. Optionally lower the spread limit (for example to
   3 EV) or name float DNG as the later remedy.

9. **Low: repeated frames.** `runExportBatch` collapses a repeated input ("index of its first
   occurrence"), so a run given the same path twice hands over fewer frames than `{inputs}` lists.
   B7a should refuse duplicate frame paths with `invalid_argument`, and B8 should report that as a
   usage error.

10. **Low: per-handle libtiff handlers need the `…Ext` open functions.** `TIFFOpenW` takes no
    `TIFFOpenOptions`. D0 should use `TIFFOpenExt` and `TIFFOpenWExt` (4.5+), or errors during
    opening go to the global handler, which Qt's TIFF plugin may own.

11. **Low: pin the LibRaw parameter the round trip depends on.** The embedded DNG matrix is used
    because `use_camera_matrix` defaults to 1 at `open_file` time. arraw sets its parameters after
    opening (`RawImport.cpp:451`–`:460`) and never sets this one. Option: name the dependency in D2
    (a comment and the 80D test). Setting it before `open_file` would follow ADR 005's "every
    parameter set".

12. **Low: "arraw shows the same picture" (plan, open question 4) is overstated for an ordinary DNG
    export.** Only noise reduction, lens, spots, geometry, WB and Exposure are baked in. The base look
    the user chose, tone, colour and masks are lost. Reopening also applies the RAW default colour
    noise reduction a second time, and the lens EXIF invites a second lens correction. Reword this.
    Optionally D3 could write a sidecar with NR off, as the hook result does.

13. **Low: L1's first test is underspecified.** `defaultStateFor` gives a RAW colour noise
    reduction. "A default-settings linear render returns the decoded camera values" holds only with
    NR off, or when compared against a denoised decode. Say which.

14. **Low: D1's matrix test reimplements LibRaw's maths, so it can share an error with the writer.**
    libtiff and LibRaw are both linked by D1. Add one real case there: write a DNG, open it with
    `rawimport`, compare `CameraNative`. Then D1 is self-checking before D2's wider cases.

15. **Low: the free-space estimate is unclear for rendered modes.** "The frames' bytes" do not exist
    before hand-over. Specify width × height × bytes per sample (12 for float RGB, 6 for 16-bit), and
    source file sizes for original mode.

16. **Low: alpha in tools' TIFFs.** `readLinearTiff` treats the fourth sample as alpha but does not
    say whether associated (premultiplied) or unassociated `ExtraSamples` alpha is divided out. Add a
    test for each. It matters at enblend's feathered edges if any are partial.

17. **Nits.**
    - ADR 063 §2: "gets the gain `B_min − B_i` (never above 1)" mixes EV and gain. Say "Exposure
      `B_min − B_i` EV (a gain of at most 1)".
    - external-tools-plan.md's "Tests" row ("small TIFFs … a fake tool script") predates the compiled
      `arraw-fake-tool` and the frames generated at test time. Annotate it.
    - ADR 063 §1 and B7a should say that ignore settings and original never pass the open shot's
      document. Otherwise its unsaved edits leak into ignore settings.

## Over-engineering

Nothing to remove that the user did not ask for:
- the four modes, the custom-tool dialog and the cross-file-system no-replace move are user
  decisions or round-1 fixes;
- B11b and D4 are correctly contingent or optional.

L5 to L7 (CLI, app and Python for linear formats) are not needed by B4. They could follow the hook to
reach the user's priority sooner, but the user asked for ordinary formats now, so the order stands.

## Testability without the real tools

Good:
- B1 to B10b run on `arraw-fake-tool` (`merge` copying the first frame is enough for B7b's colour
  checks);
- L1 to D3 need only libtiff and LibRaw;
- B11's `[real]` cases skip here and are required on Linux CI through `ARRAW_REQUIRE_MERGE_TOOLS=1`.

D0 and later cannot build in this container until the image has `libtiff-dev` (open question 5). The
workflow should check `pkg-config --exists libtiff-4` at D0 and stop with that message, rather than
fail inside CMake. B5 and B6 can run meanwhile, as the plan already says.

## Resolution

Open for the architect and the user. Findings 1, 4, 5 and 7 change the design. Finding 1 needs a
decision among (a), (b) and (c). Findings 2, 3 and 6 change the plans' text and step list. The rest
are edits within the named steps. Both ADRs stay proposed.

**Decided by the architect, 2026-12-20:** all findings accepted; finding 1 as (a) plus (c)
(neutralise blown pixels toward their largest channel in the linear render, document the loss of
the clip below a gain of 1); finding 4 widened to every export format by `sidecarPath`'s rule;
finding 7 as its first option; the optional sidecar of finding 12 rejected. Details, one line per
finding, in `docs/ideas/linear-dng-plan.md`, "Review resolution". Both ADRs stay proposed.
