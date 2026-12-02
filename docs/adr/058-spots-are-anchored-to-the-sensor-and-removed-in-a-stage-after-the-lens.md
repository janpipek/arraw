# Spots are anchored to the sensor and removed in a stage after the lens

Status: accepted, 2026-12-02; implemented on branch `spots` (plan steps 1 to 6); the hand check
(step 7) is open. The plan is [spots-plan.md](../ideas/spots-plan.md).

A photographer wants to remove sensor dust and small distractions (`desired-features.md`). `origin/old`
had a clone tool (its ADR 0017) whose on-image interaction worked well. This ADR keeps that
interaction and decides where the tool sits in the rewrite: its frame, its stage, what it computes and
how it is stored. These decisions are made by the user (2026-12-02):

- **Frame.** Spots are stored in the **sensor frame** ([ADR 009](009-reference-frames.md)),
  normalised, and shown and cloned on the corrected image.
- **Stage.** A stage **after Lens and before the chain**: Denoise → Lens → Spots → Pointwise. This
  replaces ADR 050 §7's "a stage before Lens".
- **Scope.** `old`'s feathered clone, plus editable **radius and feather**, plus a **Heal** mode per
  spot.
- **Heal** is a **low-frequency match**. The alternatives are recorded below.
- **Execution.** A **CPU stage** in the stage table. Sizes are long-edge fractions, so a preview and
  the export agree.
- **Persistence.** A native list on `DevelopState`, per photograph, with undo and snapshots; **never**
  in presets or copy/paste ([ADR 021](021-a-photograph-is-developed-from-a-develop-state.md)). `old`
  sidecars are not read. No Adobe `crs:` interop.
- **Limits.** At most **64** spots; a radius of at most **10 %** of the long edge.

## What `old` did

`origin/old` (ADR 0017 there; `src/develop/Spot.*`; `ImageViewport::drawSpotOverlay` and
`hitTestSpot`):

- **Kept: the interaction.** A click places a spot and picks a source automatically. The overlay draws
  the destination circle solid, the source circle dashed, a dashed line between them and a round
  handle at each centre. A handle drag moves that end live, and the release is one undo step. A Spots
  tab lists the spots with Delete, and `Q` selects it.
- **Kept: the weight.** `1 - smoothstep` of the normalised distance over a band from `1 - feather` to
  1.
- **Not kept: where it ran.** `MainWindow` held clean and "spotted" copies of the preview and
  full-size buffers and re-spotted them itself, and the CLI applied spots by a separate call. Every
  caller had to remember, as with `old`'s lens corrections (ADR 050).
- **Not kept: the frame.** Coordinates and radius were pixels of the decoded buffer, which in `old`
  was already lens-corrected. Changing the lens moved every spot off its dust, and a preview needed
  its coordinates scaled by hand (`scaleSpots`, fixed twice more on the branches `spot-removal` and
  `better-spot-placement`). ADR 0017 called normalisation pointless, because spots never travel; the
  preview is what made it necessary.
- **Not kept: fixed sizes.** The radius was 5 % of the short edge and the feather 0.5, neither
  editable.
- **Not kept: nearest-pixel sampling.** The source was `round`ed per pixel, which shows as a faint
  grid at a non-integer offset. Pixel centres were also taken at integer coordinates, half a pixel off
  the convention used here (pixel *i* spans [*i*, *i*+1), as `BrushRaster.h` has it).
- **Changed: overlapping spots.** `applySpots` read the *input* buffer for every spot, so spots were
  independent of their order and a spot could not clone a patch another had made. Here they are
  sequential (§4).

## What exists today (verified against the code, 2026-12-02)

- **The stage table** (`src/core/StageTable.h`): Denoise, Lens, Pointwise, Geometry, Resize, Effects,
  with `runs`, `sizeAt` and `keepsRung` (a rung is kept for Denoise and Lens only when they run).
  `stagesOf` (`ProcessingPlan.h`) has one group per stage, pinned by a `static_assert`.
- **The forward lens map exists.** `correctedFrom(const LensCorrection&, SensorPoint)`
  (`include/LensCorrection.h`) gives the corrected position of a sensor point by Newton's method on
  the radial table, and `std::nullopt` where the distortion cannot be undone. `sensorFrom` is its
  inverse, for the pointer.
- **How brush dabs use it.** `brushFrameOf(lens)` (`LocalPlan.cpp`) copies only the distortion table,
  centre, aspect and fill scale, so vignetting and lateral CA never move a stroke, and gives null with
  no distortion. `mapDabs` (`BrushRaster.cpp`) maps each dab centre forward; when `correctedFrom`
  fails the dab keeps its unmapped position. Radii are not mapped. The corrected frame keeps the
  source's size (ADR 050 §3), so a long-edge radius is the same number of pixels in both frames.
- **The Lens output** is `RgbaF32` in the source's encoding. A RAW decodes to linear camera RGB and
  any other file to linear Rec.2020 (`ImageImport.cpp`), so what the Spots stage reads is always
  linear. When Lens collapses, the input may be the `RgbaU16` source, which the Lens case already
  converts to float before its pass (`Develop.cpp`).
- **The GPU backend** can read a device image back (`DeviceImage::readBack`) and upload a host buffer
  (`GpuContext::upload`), which is all that §6 needs.
- **Regions** are cut after Geometry, in the Resize stage ([ADR 025](025-a-render-may-be-a-region-of-the-frame.md)).
  Every earlier stage runs on the whole frame.
- **Persistence.** `sidecarVersion` is 2 ([ADR 051](051-the-sidecar-is-versioned-as-a-whole-and-old-versions-are-read-forever.md),
  amended by [ADR 056](056-snapshots-are-per-photo-looks-with-independent-history-and-sidecar-storage.md)).
  A snapshot stores its state with `stateToJson` (`Sidecar.cpp`), which already carries the masks.
  Copy and paste work on `DevelopSettings` and the negative's sections and leave the lists alone.
  There are no develop presets yet, only export presets (ADR 054).
- **Unknown sidecar keys.** `readUnknownKeys` reports each `arraw:` property it does not know, and a
  write keeps it (`arraw:futureKnob` in `test_Sidecar.cpp`).
- **Thumbnail keys** hold the settings JSON and, when there are masks, the masks' JSON
  (`ThumbnailCache.cpp`, `SnapshotThumbnails.cpp`). Spots are not in them.
- **The mask overlay never takes the wheel.** `MaskOverlay::wheelEvent` hands it to the view, which
  zooms. The brush is resized with `[` and `]` (`keybindings.md`). `Q` is already listed there for the
  Spots tab.

## Decision

### 1. The model

`include/Spots.h`:

```cpp
enum class SpotMode { Clone, Heal };
struct Spot {
    SpotId id;
    SensorPoint destination; // normalised sensor frame (ADR 009)
    SensorPoint source;      // normalised sensor frame
    float radius;            // long-edge units of the sensor frame
    float feather;           // 0 to 1; inner radius = radius * (1 - feather)
    SpotMode mode;
};
```

- `DevelopState` gains `spots` and `nextSpotId`. Ids start at 1 and never go down, as for local
  adjustments (ADR 044). `SensorPoint` is the brush's (`BrushStrokes.h`).
- `validate(const DevelopState&)` refuses more than `maximumSpots` (64), a zero, repeated or
  too-high id, a position outside [0, 1], a radius outside `minimumSpotRadius` to `maximumSpotRadius`
  (0.10), a feather outside 0 to 1, and anything not finite. A source whose disc leaves the frame is
  clamped when placed or dragged (§7), and so never reaches the render from the app.
- `resetState` clears the list and keeps the counter, as it does for masks.
- Defaults (radius, feather, `minimumSpotRadius`) are set in plan step 1, starting from `old`'s: 5 %
  of the short edge is 3.3 % of the long edge at 3:2, and a feather of 0.5.

### 2. Where it runs: `Stage::Spots`, after Lens

The table gains a row between Lens and Pointwise, with `ProgressStep::Spots`, a plan block
`ProcessingPlan::spots` (a `SpotsPlan` in `stagesOf`), a rung, and a `case` in each backend. An empty
list is the default block: the pass does not run, its boundary collapses onto Lens, and default
render digests do not change. `keepsRung` keeps the Spots rung when the pass runs, as for Denoise and
Lens.

- **Cached.** A spot edit resumes from the Lens rung, or the Denoise rung with lens corrections off,
  and decodes nothing. A develop edit resumes from the Spots rung.
- **One place.** Preview levels, thumbnails, export, `sample` (the curve input and the histogram), the
  CLI and Python get spots through the plan. No caller can skip them, which was `old`'s defect.
- **Before the chain.** The Presence context (ADR 041) and every mask read the spotted image.

### 3. The plan block: the forward map, resolved on the CPU

`spotsPlanFor(state, lens)` resolves every spot, as every block is resolved (ADR 009): each
destination and source is mapped through `correctedFrom` with the brush's frame (`brushFrameOf`:
distortion, centre, aspect and fill; vignetting and lateral CA move nothing). With no distortion the
map is the identity. Where `correctedFrom` fails the spot keeps its unmapped position, as a dab does.
Radius and feather are not mapped.

The block holds the resolved list in normalised corrected coordinates and long-edge units, never
pixels, so it is the same for every pyramid level and decode size. It is compared by value. ADR 011
asked for "a long Spot list" to be compared by revision; 64 spots of about 30 bytes do not need it.

### 4. The pass

Per spot, **in list order, each reading the output of the spots before it**, so that a later spot may
clone over a patch an earlier one made:

- **Weight** at each pixel centre of the destination disc: `w = 1 - smoothstep(1 - feather, 1, d)`,
  `d` the distance from the destination over the radius, in long-edge units.
- **Sample** the source at the same offset, **bilinear**.
- **Clone:** `out = lerp(dest, src, w)`.
- **Heal:** `out = lerp(dest, src + (ringMean(dest) - ringMean(src)), w)`, per channel. `ringMean` is
  the mean over an annulus just outside the radius, its width a fixed fraction of the radius (set in
  plan step 2, never in pixels). Pixels of a ring outside the frame are left out of its mean. The
  texture comes from the source; tone and colour come from the destination's surroundings.

The pass works in the stage's own encoding, which is linear (§ "What exists today"), so the heal
offset is additive in linear light. It may leave values below zero, which the float rung keeps, as
the Lens rung keeps a gain above 1. The ring means cost O(radius) per spot, and the whole pass is at
most 64 discs of 10 % radius.

**Scale.** The pass reads normalised coordinates, so a quarter-size preview clones the same content
as the export. It is not bit-identical to a downscaled export: bilinear sampling and smoothstep at
coarser pixel centres differ by sampling error, held by a tolerance test in plan step 2. A spot can
be under a pixel wide on a coarse pyramid level; `minimumSpotRadius` is chosen with that in view.

### 5. Regions

A region is cut after Geometry (ADR 025), so the Spots stage always has the whole frame, and a region
render is the crop of the whole render, bit for bit. When earlier stages are one day restricted to a
region's footprint, the Spots stage's reach is not a margin: it is, for each spot whose destination
disc and ring meet the footprint, its source disc and ring plus one pixel for the bilinear taps, and,
because spots are sequential, the same again for every earlier spot whose destination meets those.
`spotsReach` is to be written then, beside `denoiseReach` and `presenceReach`.

### 6. The GPU reads back

The pass is CPU code. The GPU backend's `case Stage::Spots` reads the rung back, runs the CPU pass and
uploads the result, **only when the list is not empty**, so a photograph without spots costs the GPU
nothing. Plan step 3 measures the round trip at 24 MP and this ADR records it as a known cost. A GPU
pass, held to the CPU by a per-stage test as the Lens pass is (ADR 050 §9), is the upgrade path if
the measurement calls for it.

### 7. Interaction

Modelled on the mask overlay (`MaskOverlay`, `MaskViewMapping` in `src/app/MaskEditing.*`, whose
widget ↔ corrected ↔ sensor conversions are tested for rotation and mirroring):

- `SpotOverlay` draws as `old` drew. A click places a spot; the handles drag either end; the circle
  body moves both; the selected spot is drawn brighter.
- **Auto-source:** 10 % of the long edge to the right, to the left if that leaves the frame, then
  clamped inside it.
- **Radius** with a slider and `[` / `]`, as the brush. **Feather** with a slider. **Mode** with a
  Clone / Heal selector, shown per row.
- A **Spots tab** in the develop dock ([ADR 048](048-the-develop-dock-has-adjustments-and-masks-tabs-and-collapsible-groups.md))
  with the list, the three controls and Delete. `Q` selects it and the overlay shows while it is
  selected. The tab-follows-mode rule stays for Masks only.
- Edits use the mask protocol (`editStarted`, `stateEdited`, `editFinished`, `editCancelled`): one drag
  is one history step ("Add spot", "Move spot", "Delete spot"). Live drags resume from the Lens rung.

### 8. Persistence and copying

- **Sidecar.** `arraw:spots`, a sequence beside `arraw:localAdjustments`, and `arraw:nextSpotId`,
  written when the list is not empty or the counter is above 1, as the masks are. Unreadable entries
  are dropped with a notice, as unreadable masks are. `readUnknownKeys` learns the two keys.
- **Version.** ADR 051's rule raises the version only for a change an older reader would get wrong,
  and an optional key whose absence means the old behaviour raises none (the lens keys added none).
  Without a bump, a build from before this ADR reports `spots` as unknown, renders and exports without
  them, and keeps the key on save; but a snapshot it creates is written through its own `stateToJson`
  and so lacks the spots. A bump to 3 makes that build refuse to write instead. **Open, for plan step
  1**: the default is no bump, since the project has one user and one build at a time; ADR 056's
  amendment of ADR 051 bumped for snapshots, which is the precedent for the other answer.
- **State JSON.** `stateToJson` gains `"spots": {"nextId": n, "spots": [...]}`, always written, and
  `applyStateJson` replaces the list whole when the key is present, as for `localAdjustments`.
  **This is required**: snapshots store their state through it, so without it a snapshot would lose
  its spots.
- **Not carried:** the settings JSON (`settingsToJson`), copy and paste, and presets when they exist.
  A spot belongs to its photograph's dust (ADR 021).
- **Snapshots** store spots with the rest of the state, and undo and redo restore them; nothing new is
  needed in ADR 056's machinery.
- **Thumbnail keys** (`ThumbnailCache`, `SnapshotThumbnails`) gain the spots' JSON when the list is not
  empty, so keys of photographs without spots do not change.
- **`old` sidecars** are not read. **Adobe `crs:` spots** are neither read nor written: they are in
  Adobe's frame and their heal is Adobe's, so a round trip could not hold.

### 9. CLI and Python

Export, thumbnails, the CLI and Python render the state through the one driver and need nothing
more. `arraw info` prints a spot count, as `old` did, and not the geometry. Python binds `Spot`,
`SpotMode` and the list. There is no CLI verb to author spots in v1.

## Consequences

- **Interface changes.** `Stage` and `ProgressStep` gain a value, and values after Lens shift by one
  (Python binds them by name). Both backends gain a `case`.
- **Memory.** One more float rung of source size when the list is not empty and level 0 is laddered:
  about 384 MB at 24 MP.
- **Cost of a change.** A spot edit costs one Spots pass plus the chain. A lens toggle now also re-runs
  Spots. On the GPU a render that runs the pass pays a read-back and an upload (§6); see the
  amendment of plan step 3 for which renders those are.
- **A lens toggle keeps spots on their dust, and keeps their size.** The centres follow the content
  through the forward map. The radius is the same number in both frames, while the content is
  magnified by the fill scale and the local distortion, a few percent at most. The brush makes the
  same trade.
- **Order matters.** Moving or deleting an earlier spot can change what a later one cloned. This is
  documented and tested, and the list is in the order the spots were added.
- **No region saving.** A spot pass, like Denoise and Lens, runs on the whole frame whatever the
  region (§5).
- **Amendments.** ADR 009 (the spot pass after Lens, mapped forward), ADR 045 (the new stage and
  rung), ADR 048 (the Spots tab) and ADR 050 §7 ("Spots, later" is replaced) gain a note each.

## What was rejected, and why

### Heal

- **Poisson, or gradient-domain, blending.** Solve for destination pixels whose gradients are the
  source's and whose boundary is the destination's surroundings. It is seamless on any background,
  including a gradient across the spot, which the low-frequency match handles only to first order.
  It lost because it is iterative (a multigrid or a few hundred Jacobi sweeps per spot), its result
  depends on the pixel grid it is solved on, so a quarter-size preview and the export would differ by
  more than sampling error, and it needs either a CPU solver per pass or a multi-pass GPU one. For dust
  on sky and walls, the common case, the mean match is visually the same. It remains the upgrade path
  for Heal, as a third mode or a replacement, if hand checks show seams on gradients.
- **Content-aware fill, patch-based (PatchMatch) or learned (inpainting networks).** No source to pick.
  It lost because its output is not a pure function of a few stored numbers at every scale (a patch
  search at preview size finds other patches than at export size), a learned model brings a runtime
  and weights into core, and both are a step towards generative editing, which belongs with layers in
  the parked ideas, not with dust. A content-aware *source suggestion* for the auto-source remains
  open; it needs no change to the render.
- **Plain clone only**, as `old`. Least code. It lost because dust on a gradient or near a vignetted
  corner leaves a visible tone step when the source is a short distance away, and the user asked for
  Heal.

### Stage

- **Before Lens** (ADR 050 §7's sketch). Spots would be applied in the frame they are stored in, with
  no map. It lost because vignetting and lateral CA would then be applied after the clone: a source
  and a destination at different distances from the optical centre get different gains and
  different colour fringes, so a clone perfect before correction shows a step after it. Healing
  before vignetting would also match tones that the correction then changes. The forward map already
  exists for the brush, so its price is small.
- **Before Denoise.** The clone would copy noise as noise, and noise reduction would see one
  continuous field. It lost because noise reduction reads the as-shot luminance of unresampled
  pixels (ADR 039), and a bilinear source sample is resampled, smoother noise inside every spot; the
  same vignetting and CA objection applies; and every spot edit would re-run noise reduction, the
  slowest pass.
- **In the pointwise chain, or after Geometry.** The chain is per-pixel and cannot read another
  pixel. After Geometry, a spot would be clipped by the crop and its source could lie outside it.

### Frame

- **The corrected frame**, as `old` (in buffer pixels). No map at all. It lost because a lens toggle,
  an amount change or a database update would move every spot off its dust, which ADR 009 exists to
  prevent; and `old` showed the cost of pixel coordinates in its preview fixes.

### Where it runs

- **A GPU pass now.** No read-back. It lost for v1 because sequential spots are 64 dependent passes or
  one shader looping over every spot per pixel, the ring means are a reduction, and both need a
  per-stage parity test; the CPU pass is small, and a photograph without spots never pays the
  round trip. §6 keeps the door open.

### Smaller choices

- **Order-independent spots** (all reading the stage's input, as `old`). A patch could never cover a
  patch, and a spot placed over a cloned area would clone the dust back.
- **Nearest-pixel sampling**, as `old`. The grid shows at non-integer offsets, and the preview's
  offsets are never integers.
- **Per-spot opacity, rotation or scaling of the source.** Not in v1; feather is the only softness
  control and a clone is a pure translation.
- **Spots in `DevelopSettings`**, or travelling with copy/paste. Ruled out by ADR 021.

## Open

- The sidecar version (§8): decided in plan step 1, version 3 (see the amendment below).
- The cost of the GPU read-back at 24 MP (§6): measured on llvmpipe in plan step 3 (see the
  amendment below); still open on a hardware GPU.
- ~~Whether the wheel should resize a spot under the pointer.~~ Decided in the step-5 amendment:
  the wheel zooms; `[` / `]` resize.
- ~~Whether the overlay hides with the mask overlays under the existing hide-chrome toggle.~~
  Decided in the step-5 amendment: `O` and an Overlay button hide the marks; F12 does not.

## Amendment: the sidecar goes to version 3, and the defaults (plan step 1, 2026-12-02)

§8 left the version open with "no bump" as the default. Plan step 1 decides the other way:
**`sidecarVersion` becomes 3** in the step that adds `arraw:spots`.

- **Spots are a key an older build must not ignore** (ADR 051's own test). They join
  `DevelopState`, so they travel wherever a state is written whole. The lens keys raised nothing
  because they belong to the negative, which a write touches key by key, so an older build leaves
  them alone. A version-2 build that keeps `arraw:spots` as an unknown key still gets three things
  wrong, all silently. A snapshot it creates goes through its own `stateToJson`, so it has no spots,
  and restoring that snapshot in a newer build removes them. Its Reset all (`resetState`) leaves
  `arraw:spots` in the file, so the spots come back the next time the photograph opens. Its export
  and thumbnail show the dust. It does report `spots` as an unknown key, but that report does not
  stop it writing.
- **"One build at a time" does not hold.** The RPM (ADR 046) installs a released build next to
  the development build, and both open the same folders.
- **What 3 gives instead.** A version-2 build still opens the photograph and renders what it
  understands. It reports `NewerSettingsVersion`, which says why the dust is back, and refuses
  every write, marks included, as ADR 056's amendment already arranged for version-1 builds. One
  loud failure replaces three silent ones.
- **Cost.** One constant, a frozen `tests/fixtures/sidecars/v3/` fixture, and the test literals
  that name the current or a newer version.
- **Every write stamps 3**, whether or not the photograph has spots, as every write stamps 2 under
  ADR 056. The alternative was a per-feature version: stamp 3 only when there are spots, 2
  otherwise. It was rejected because ADR 051 versions the file as a whole, and a minimal-version
  writer would have to know which keys need which version, including the keys inside snapshot
  states.
- **The state JSON stays at `settingsJsonVersion` 1.** Its reader ignores a top-level key it does
  not know. Inside a sidecar the sidecar's version governs the snapshot states, and copy, paste and
  presets never carry spots.

**Defaults** (§1 left them to this step):

- `minimumSpotRadius` = 0.001 of the long edge: 6 px at 24 MP, 1.5 px on a 1500 px preview level.
  Smaller dust is below what a preview can show being removed.
- The default radius is 0.02 (120 px at 24 MP). `old`'s 3.3 % (200 px) is several times a typical
  dust speck on APS-C at f/8 to f/16 (10 to 60 px across), and a larger disc makes a matching
  source harder to find. The radius is now editable, so the default only sizes the first spot.
  The hand check (step 7) may change it.
- The default feather is 0.5, as `old`'s.
- The default mode is **Heal**. Dust is the main use, and Heal matches tone across vignetting
  residue and gradients, where a plain clone leaves a step (Lightroom defaults to Heal for the
  same reason). Clone stays one click away.

## Amendment: the pass's numbers and edge rules (plan step 2, 2026-12-02)

§4 left the heal ring's width to this step. Measured on a NumPy prototype of the pass before the C++
(gradients, a dust blob, a quarter-size level made by two `halved`):

- **The heal ring is 0.5 radius wide**: pixel centres at a distance from 1 to 1.5 radii of the
  destination (`spotRingWidth`). The deciding case is the smallest spot on a preview level:
  `minimumSpotRadius` (0.001) is 1.5 px on a 1500 px level, where a ring 0.25 radius wide can hold
  no pixel centre at all, depending on where the centre falls, and one 0.5 wide holds at least 7.
  Noise does not decide it: a ring of 0.25 already averages over 60 pixels at 6 px radius. Width
  costs little locality, since a linear tone across the spot is matched exactly at any width (next
  point). The cost is the ring's area, 1.25 times the disc's.
- **The two rings are paired.** The ring means of §4 are taken over the same set of offsets from
  the two centres: an offset counts only when its destination pixel is in the frame and its source
  position lies where bilinear sampling interpolates without clamping (centre-index 0 to size − 1 on
  each axis). This refines "pixels of a ring outside the frame are left out": leaving out a pixel
  of one ring leaves out its partner in the other. With the same offsets, the offset of means is
  exactly the tone difference between the centres for any tone linear across the spot, so Heal
  leaves no step on a gradient even where a ring is cut by the frame. When no offset counts (a
  destination in a corner with its source in the opposite one), the offset is zero and Heal is a
  clone.
- **The ring means cost O(radius²)** per spot, the same order as the disc, not O(radius) as §4
  said; the pass is still at most 64 discs and rings of 10 % radius.
- **Edges.** Destination pixels outside the frame are skipped. A source position off the frame
  reads the edge pixel (bilinear taps clamped), as the Lens pass does; the app keeps sources inside
  (§7), but the forward map may push one out.
- **Within one spot** every pixel reads the image as it was before that spot, so a source that
  overlaps its own destination copies the original, not the spot's own output. Spots still read
  the output of the spots before them (§4).
- **Alpha** is sampled and blended with the colour, as the Lens pass resamples it; the heal offset
  applies to colour only.
- **Feather 0** is a hard edge (weight 1 inside the radius, 0 at and beyond it); `smoothstep` with
  equal edges is not evaluated.
- **No widening of small spots.** Unlike a brush dab (`minimumDrawnRadius`), a spot is not drawn
  wider than its radius on a coarse level: its dust shrinks with the level, and a widened disc
  would replace more than the dust and break the preview's agreement with the export. Below about
  1 px of radius (thumbnails) a spot may cover no pixel centre and do nothing there.
- **The defaults stand** (radius 0.02, feather 0.5, minimum radius 0.001): the scale test of the
  prototype at feather 0.5 agrees to 0.006 at most against changes of 0.2 to 0.27, and the hand
  check (step 7) is where they may move.

## Amendment: the stage and the GPU round trip (plan step 3, 2026-12-02)

- **The stage.** `Stage::Spots` is 2 (Denoise 0, Lens 1, Pointwise 3 and so on) and
  `ProgressStep::Spots` follows `Lens`; Python binds `SPOTS`. It has a row in the stage table, a
  group in `stagesOf` and a `keepsRung` case like Denoise and Lens: its rung is kept only when the
  pass runs, so a spot edit resumes from the Lens rung (the Denoise rung with the lens off, the
  source with neither) and a develop edit from the Spots rung.
- **The block.** `spotsPlanFor` lives in `SpotRemoval.h`, beside the pass. It is resolved in the
  pixel and the photograph overloads of `planFor`, and not in the encoding-only one, which has no
  lens. `sameAtTap` compares the block, since the curve input and the histogram read the spotted
  image.
- **The CPU case takes its input.** The pass writes in place, so an owned buffer is handed over and
  a borrowed rung is cloned: 95 ms at 24 MP, outside the step's share, as for Geometry.
- **Progress weights.** One unit per loop: 5 µs per loop, plus 29 ns per pixel of the disc's box and
  11 ns per pixel of the ring's box (release build, 12 threads, single-band boxes). Larger spots run
  on several bands and are over-weighted, which skews the bar only inside this step.
- **Measured** on llvmpipe (Mesa 26.0.8, LLVM 21), Vulkan, release build, 6000x4000 `RgbaF32`
  (366 MiB), medians of 5: read-back 245 ms; upload 157 ms (about 0.40 s per pass); host pass: 10
  Heal spots at r 0.02, 30 ms; 64 Heal spots at r 0.10, about 1.0 s. A later rerun of the hidden
  bench on a busier machine gave 295 ms and 175 ms, so the order is a few tenths of a second.
  **No hardware GPU was available**: `[.spotsbench]` (`tests/gpu/test_GpuSpots.cpp`) measures one.
- **Correction to Consequences.** The round trip is paid only by renders that run the pass: fresh
  renders (export, thumbnails, the first preview of a level), spot edits, lens edits and
  noise-reduction edits. Develop edits resume from the resident Spots rung. `sampleOnGpu` renders
  from the source and pays it at the sample's size.
- **Decision.** Keep the read-back. The GPU pass remains the upgrade path if the hand check (step 7)
  on a hardware GPU shows spot drags lagging.

## Amendment: the editing rules (plan step 4, 2026-12-02)

- **Core and app split.** `SpotEdits.h` (core) holds the list rules: add with the counter's id,
  remove, replace, find and `canAddSpot`, normalising only the spot edited. `app::SpotEditing`
  holds the geometry: hits, placement, drags, resizes and frame clamping. A state knows no aspect
  ratio, so the core cannot keep a source disc inside the frame; `Spots.h` says so and points at
  the app.
- **The corrected frame, not the crop, clamps.** The Spots stage runs before Geometry, so content
  outside the crop is legitimate source material, and a spot stays valid under any later crop, turn
  or straighten edit. The crop is looked at only to accept a placing click and to prefer an
  automatic source whose handle is visible.
- **Destination centre, source disc.** The destination's centre is clamped to the frame (dust sits
  at edges, and the pass skips destination pixels off the frame); the source's whole disc is kept
  inside it.
- **"Kept" never jumps.** A drag clamps with `clamp(target, min(lo, atPress), max(hi, atPress))`:
  an end already outside its range (after a lens toggle, or from Python) stays or moves inward on a
  small drag, never jumping to the range and never going further out. Placement and resize clamp
  outright. Every drag is computed from the spot at the press, and an end that does not move is
  copied bit for bit, never round-tripped through the lens.
- **Automatic source.** 0.10 long-edge units from the destination, but at least 2.5 radii so the
  discs never overlap at large radii. The directions are screen right, left, below, above, so a
  turned or mirrored picture behaves as seen. The first whose disc fits inside the crop wins, else
  the first inside the corrected frame, else the right one; then it is clamped to the frame. This
  extends section 7's "right, else left, then clamp".
- **Hit targets.** The destination disc away from its dot is Body (moves both ends); the source
  disc, and its dot, grab the Source alone. This is a judgement the user can reverse in one line of
  `spotAt`. The selected spot is looked at first, then the others from the last in the list (drawn
  on top); dots before discs; any spot can be dragged without selecting it first.
- **Dot reach.** `min(10, max(4, radiusPx / 2))` logical pixels, so the Body ring stays grabbable
  on the default 0.02 spot at fit zoom (about 16 px); with the plain 10 px mask reach nearly the
  whole disc would be the destination dot.
- **Body drag.** Both ends get one delta, clamped per axis to the intersection of the two ends'
  allowed intervals: the offset between them is kept and the spot slides along an edge.
- **A click beside the picture places nothing.** `placedSpot` returns nothing for a press outside
  the developed frame, instead of a spot clamped to an edge the user did not point at.
- **`describeChange` gains spots.** A `SpotListChange` (added, removed, reordered, and per-field
  changes) is described in core, Qt-free, so the history wording of plan step 5 only writes the
  words. The counter alone is not described.

## Amendment: the GUI (plan step 5, 2026-12-02)

1. **The spot mode and the Spots tab are one**, as Masks are: the tab is selected exactly while
   the mode is on and the overlay shown. `Q` toggles it, choosing the tab enters it, choosing
   another leaves it, Esc with nothing to cancel or deselect leaves it, and C, M, picking,
   switching photograph and closing leave it. An independent overlay would make a "Spots tab, no
   overlay" state. At most one of the crop, mask and spot overlays is shown.
2. **Hiding the overlay:** `O` and an Overlay button show or hide the marks; F12 does not (it hides
   panels, ADR 047, and does not hide mask handles either, so there was nothing to join). `O`
   already means "overlay" in the crop and mask modes. The marks are shown again on every entry to
   the mode, and a press while they are hidden only shows them, so no one edits what they cannot
   see. The same holds for Delete, Backspace and `[` / `]` with a spot selected: the first press
   shows the marks and edits nothing.
3. **The wheel always zooms** and never resizes a spot; `[` and `]` do. This matches the mask mode.
4. **Mouse:** a click (within `maskClickDistance`) on the picture with no hit places a spot with the
   current style as one edit and selects it; a drag that starts on empty picture pans (placing on
   press would make every pan start with a spot); a click beside the picture clears the selection;
   a press on any part of a spot selects it and starts a drag, which is one edit; middle drag, Alt
   and Space with a left drag pan.
5. **Controls act on the selected spot**, else on the style of the next spot (view state, not an
   edit). Editing the selected spot also sets the style, so the next spot matches the last one
   adjusted. The style is kept in `QSettings` under `spots/`, as the brush settings are under
   `brush/`.
6. **`[` and `]`** resize the selected spot by 1.25 as one history step per press (merging repeats
   needs session machinery for little gain); with none selected they step the style's radius.
   Ignored during a gesture.
7. **History words:** "Add Spot N", "Remove Spot N" (not "Delete", to match "Remove Linear 1"),
   "Move Spot N", "Resize Spot N" (also when the source was pulled inside), "Spot N: Feather 40%",
   "Spot N: Heal", "Edit Spot N", "%n spot changes", "Reorder Spots", and "%n changes" for mixed
   steps. N is the 1-based place in the list, as the list rows show.
8. **Drawing:** unselected spots as `old` drew them (dashed link, solid destination circle, dashed
   source circle, round dots); the selected one opaque over a dark rim with a dotted feather ring.
   Dots are 5 px, shrunk on small discs, rather than `old`'s 8 px, which would fill the default
   0.02 spot at fit zoom. Nothing is clipped to the picture: a source may lie outside the crop.
9. **`SpotsPanel` is owned by `DevelopPanel`**, as `MasksPanel` is: one pending slider edit at a
   time, one label column, one `finishPendingEdit()`.
10. **Reset All's question counts spots**, since the reset removes them.
11. **A full list (64):** a click places nothing and the status line says so; the panel's hint says
    so too.
12. **The snapshot panel rests in the spot mode**, as in the mask mode, because Esc and Delete
    belong to the mode.

## Amendment: the surface (plan step 6, 2026-12-02)

1. **`info`** prints `  spots: N` after the local adjustments, only when there are spots: a count,
   as section 9 says, without places or modes. `--json` gives `"spotCount": N`, always, 0 included
   (also under `--no-sidecar`). The key is not `"spots"`, which stays free for the state document's
   `{"nextId", "spots"}` object should a script ever need the geometry. The help says so.
2. **Python** binds `SpotMode`, `Spot` (frozen, keyword-only; `radius` and `feather` read back as
   their shortest decimal, as `Stroke`'s numbers do), `DevelopState.spots` and `next_spot_id` (the
   counter kept above the ids, as for masks), and `Photo.spots`, `add_spot`, `with_spot` and
   `without_spot` over `SpotEdits.h`.
   - `add_spot` takes its source: the automatic source needs the corrected frame's aspect and the
     crop, which are the app's (step-4 amendment).
   - Python does not keep the source disc inside the frame; the pass reads edge pixels where it
     leaves.
   - `describe_change`'s spot part is not bound, as its mask part is not.
   - A float field's constructor default is spelled as its shortest decimal.
3. **One driver, tested end to end.** No caller needed a change: the CLI's export (also with lens
   corrections, and `--snapshot`), the export queue (the window's job and a saved job), film-strip
   thumbnails and snapshot thumbnails each equal the library's render of the state with spots
   (`tests/test_SpotsEndToEnd.cpp`), and Python's render equals the CLI's bit for bit
   (`tests/python/test_spots.py`).
