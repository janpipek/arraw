# Spot removal — plan

Status: decided in [ADR 058](../adr/058-spots-are-anchored-to-the-sensor-and-removed-in-a-stage-after-the-lens.md); steps 0 to 6 done (2026-12-02), step 7 (hand check) open. Branch `spots`. Where this
plan and the ADR differ, the ADR holds.

`origin/old` had a clone-based spot tool (ADR 0017 there) whose on-image interaction worked well.
This plan keeps that interaction, and changes where the tool sits in the pipeline, how it stores
its geometry and what it can do, so that it fits the rewrite.

## Decisions (user, 2026-12-02)

| Question | Answer |
|---|---|
| Frame | Stored in the **sensor frame** (ADR 009), normalised; shown and cloned on the corrected image |
| Stage | **After Lens**, before Pointwise: Denoise → Lens → Spots → Pointwise (amends ADR 050's "before Lens") |
| Scope | `old`'s feathered clone, **plus** radius and feather controls, **plus** a Heal mode per spot |
| Heal algorithm | **Low-frequency match**; the ADR documents the alternatives properly (Poisson, content-aware) |
| Execution | **CPU stage** in the stage table; radii are long-edge fractions so preview and export agree |
| Persistence | Native sidecar list on `DevelopState`, per photograph, undo and snapshots; **never** in presets or copy/paste (ADR 021). `old` sidecars are not read. No Adobe `crs:` interop |
| Limits | At most **64** spots; radius at most **10 %** of the long edge |

## What `old` did (kept and not kept)

Kept, from `src/ui/ImageViewport.cpp` (`drawSpotOverlay`, `hitTestSpot`), `SpotRemovalPanel` and
`MainWindow` on `old`:
- A click places a spot; a source is picked automatically (10 % of the short edge to the right,
  clamped).
- Overlay: destination circle (solid), source circle (dashed), a dashed line between them, a
  round handle at each centre. Dragging a handle moves that end live; releasing commits one undo
  step.
- A Spots tab with a list ("Spot 1", ...) and Delete; `Q` selects the tab and shows the overlay.
- A smoothstep feather band inside the radius.

Not kept:
- **Where it ran:** a session object re-spotted the preview and full-res buffers itself, and the
  CLI applied them by a separate call. Here it is one stage of the one driver, so GUI, export, CLI
  and Python agree by construction.
- **Frame:** buffer pixels of the lens-corrected image. Changing the lens moved every spot off
  its dust, and a preview needed coordinates scaled by hand (`scaleSpots`, and two later fixes
  for it on the branches `spot-removal` and `better-spot-placement`).
- **Fixed radius and feather:** radius was 5 % of the short edge and feather 0.5; neither was
  editable.
- **Nearest-pixel sampling:** the source was `round`ed per pixel, which shows as a faint grid at
  non-integer offsets. Sampling here is bilinear.
- **Order-independent spots:** `applySpots` read the input buffer for every spot, so a spot could
  not clone over another's patch. Here spots are sequential.

## Design

### Model (`include/Spots.h`, `DevelopState`)

```cpp
enum class SpotMode { Clone, Heal };
struct Spot {
    SpotId id;
    SensorPoint destination;  // normalised sensor frame
    SensorPoint source;
    float radius;             // long-edge units of the sensor frame (ADR 009)
    float feather;            // 0..1, inner = radius * (1 - feather)
    SpotMode mode;
};
```

- `DevelopState::spots` and `nextSpotId`, as for local adjustments (ids never go down, ADR 044).
- `validate(const DevelopState&)` extends: at most 64; ids; positions inside the frame; radius
  within `minimumSpotRadius` to 0.10; feather within 0 to 1; finite numbers.
- `resetState` clears the list and keeps the counter. Copy settings, presets and the settings
  JSON (`settingsToJson`) do not carry it.
- **The state JSON (`stateToJson`) must carry it** (`"spots": {"nextId", "spots"}`), as it carries
  the masks: snapshots store their state through it (`Sidecar.cpp`), so without it a snapshot loses
  its spots. (Corrected by ADR 058; this line said the JSON document does not carry spots.)
- Thumbnail keys (`ThumbnailCache`, `SnapshotThumbnails`) gain the spots' JSON when not empty.
- Sidecar: an `arraw:spots` sequence and `arraw:nextSpotId` beside `arraw:localAdjustments`;
  `readUnknownKeys` learns them. Version: raised to 3 (decided in step 1, ADR 058's
  amendment).

### Render (`Stage::Spots`)

- New `SpotsPlan` block, resolved on the CPU like every plan block: each spot's **destination
  and source mapped sensor → corrected** with `correctedFrom` and `brushFrameOf`, as brush dabs are
  (`mapDabs` in `BrushRaster.cpp`; radii unchanged; a failed map keeps the unmapped position),
  normalised to the corrected frame. With no lens
  correction the map is the identity. An empty list is the default block and the pass does not run.
- Stage table row after `Lens`, a progress step, `keepsRung` true when it runs (a spot edit
  resumes from the Lens rung, or the Denoise rung with lens off; nothing is decoded again).
- Pass, per spot in list order, reading the output of the previous spot (so a later spot may
  clone a patch an earlier one made; documented, tested):
  - weight: `1 - smoothstep` of the normalised distance between `1 - feather` and 1;
  - sample the source at the same relative offset, bilinear;
  - **Clone:** `out = lerp(dest, src, w)`;
  - **Heal:** `out = lerp(dest, src + (meanRing(dest) - meanRing(src)), w)` per channel in the
    stage's encoding, which is linear (camera RGB for a RAW, Rec.2020 otherwise; the input is
    converted to float when Lens collapsed), where `meanRing` is the mean over an annulus just outside the radius
    (summed directly over the ring, not box-filtered, so cost is O(radius²) per spot). Low frequency only: texture comes from
    the source, tone and colour from the destination's surroundings.
- Pixels are scaled with the render: the pass works in normalised coordinates, so a quarter-size
  preview and the export clone the same content. Ring and radius are in long-edge units, never in
  pixels.
- Regions (ADR 025): verified, a region is cut after Geometry, so the pass always has the whole
  frame and a region is the crop of the whole render. The reach for a future footprint-restricted
  render is stated in ADR 058 §5 (not a margin).
- Spots whose source disc falls outside the frame are kept inside by the app at placement and
  dragging; `validate` refuses only centres outside [0, 1] (ADR 058, step-4 amendment).

Open: the GPU backend. ADR 015 lets a checkpoint live on a device, ADR 045 gives one `case` per
backend. The user chose CPU first, so on a GPU render the Spots stage reads the rung back, runs
on the CPU and uploads, **only when the list is non-empty**. Step 3 measures that at 24 MP and the
ADR records it as a known cost.

### Interaction (`src/app/ui`)

Modelled on `MaskOverlay` and `MaskViewMapping` (`src/app/MaskEditing.*`), whose widget ↔
corrected ↔ sensor conversions already exist and are tested for mirrored and rotated cases:

- `SpotOverlay` widget, drawn exactly as `old` drew it. Place on click; drag the destination or
  source handle; drag the circle body to move both; selected spot drawn brighter.
- **Radius:** a slider and `[` / `]`, as the brush. **Feather:** slider.
  **Mode:** Clone / Heal selector. Per spot, so a list row shows the mode.
- Auto-source: 10 % of the long edge, trying right, left, below and above in turn and preferring a disc inside the crop. Smarter
  suggestions (a nearby patch of similar tone) are a later step.
- Spots tab in the develop dock (ADR 048 reserves it) with the list, the three controls and
  Delete. `Q` selects it, as in `old`, and the overlay shows while that tab is selected; the
  tab-follows-mode rule stays for Masks only (ADR 048).
- Edits use the mask protocol (`editStarted` / `stateEdited` / `editFinished` / `editCancelled`)
  so one drag is one history step, labelled "Add Spot N", "Move Spot N", "Remove Spot N", and undo,
  redo and snapshots come free. Live drags re-render from the Lens rung.
- Checked: `MaskOverlay::wheelEvent` always hands the wheel to the view (zoom). Decided in step 5:
  the wheel zooms and never resizes a spot; `[` / `]` resize (ADR 058, GUI amendment).

### CLI, Python, export

- Export, thumbnails, the CLI and Python render the state through the same driver, so spots apply
  with no further work. `arraw info` reports a spot count, as `old` did; geometry is not reported.
- No CLI verb to author spots in v1.
- Done in step 6: `info` prints `spots: N` and JSON `spotCount`; Python binds `Spot`, `SpotMode`,
  `add_spot`, `with_spot`, `without_spot` (ADR 058, step-6 amendment).

## Steps

Each step builds, passes `just test` and `just format-check`, and is reviewed into
`docs/reviews/` before the next. Per CLAUDE.md: Opus (high) for the ADR and the render design,
Sonnet (medium) implements, Opus (medium) reviews.

0. **ADR 058** (Opus). Done, 2026-12-02. Records the decisions above and the alternatives, not only the winner:
   - Heal: low-frequency match (chosen) vs Poisson / gradient-domain (seamless on any background,
     iterative, hard to keep identical across scales) vs content-aware fill (patch-based or
     learned; no source needed, out of scope without layers; ties to parked-ideas) vs plain clone.
   - Stage: after Lens (chosen) vs before Lens (ADR 050's sketch: simpler map, but vignetting and
     CA of the source and the destination differ at different field positions) vs before Denoise.
   - Frame: sensor, mapped forward (chosen) vs corrected frame (`old`).
   - Where: CPU (chosen) vs GPU.
   Amends ADR 009 (the spot chain), 050 §7 ("Spots, later"), 048 (Spots tab) and 045 (new stage).
1. **Model.** `Spots.h`, `DevelopState`, validation, reset, snapshots, sidecar read/write with
   round-trip, clamping and unknown-version tests. Existing uncommitted changes in `Sidecar.cpp`
   and its tests are someone's work in progress: land or stash them first.
2. **Algorithm.** `core/SpotRemoval.cpp`: weight, bilinear sample, clone, heal, in the corrected
   frame, with CPU reference tests: identity when empty, feather weights, heal removes a tone
   step across a gradient, scale invariance (quarter-size render vs downscaled full render),
   overlapping spots, edges.
3. **Stage.** `Stage::Spots`, `SpotsPlan`, table row, progress step, rung rules, the forward
   map from sensor, GPU read-back path, region behaviour. Checkpoint and prefix tests: a spot edit
   resumes from the Lens rung. Measure at 24 MP.
4. **Editing logic** (Qt-free where possible, like `MaskEditing`): place, move, resize, delete,
   auto-source, clamping, conversions through `MaskViewMapping`, tested for rotation, mirroring,
   crop and a lens on.
5. **GUI.** `SpotOverlay`, the Spots tab, the mode / radius / feather controls, `Q`, history
   labels, keybindings.md. Offscreen widget tests as for the masks.
6. **Surface.** `arraw info` count, Python, `desired-features.md`, `todo.md` (the Spots tab item). Done (2026-12-02).
   There is no ADR index in `docs/adr` to update.
7. **Hand check** on real dusty Canon 80D samples, with and without lens correction, at preview
   and export size, clone and heal. Compare against `old` for the interaction.

## Open questions (default stated; tell me to change any)

- Overlapping spots read the previous spot's output (sequential). Alternative: all read the
  stage's input (order-independent, but a patch can never cover a patch).
- No per-spot opacity in v1; feather is the only softness control.
- Spots are not rotated or scaled when cloning (a pure translation), as in `old`.
- Decided in step 5: the spot marks are hidden by `O` and the Overlay button, not by F12 (hide
  panels); the marks are shown again on every entry to the mode.
