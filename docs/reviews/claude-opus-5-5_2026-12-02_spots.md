# Review: spot removal, whole feature (plan steps 1 to 6)

- Reviewer: Claude Opus 5.5 (claude-opus-5-5), 2026-12-02
- Scope: the uncommitted working tree on branch `spots`, against ADR 058 (with its five amendments)
  and `docs/ideas/spots-plan.md`. The per-step reviews (`claude-opus-5-5_2026-12-02_spots-step-*`)
  were read; this review checks the feature as a whole.
- No production code was changed. The plan's status line was left as it is because it is already
  accurate ("steps 0 to 6 done (2026-12-02), step 7 (hand check) open").

## Verdict: approve

Nothing blocks a commit. The design in ADR 058 is implemented as written, and where the code
departs from it an amendment records the change. Build, tests and formatting all pass. What is left
is the hand check (step 7, listed at the end), a handful of nits carried over from the step reviews,
and a few lines in the plan that are now out of date.

## Verification (run in the container, `ARRAW_BUILD_PREFIX=container-`)

| Check | Result |
|---|---|
| `just build` | up to date, exit 0 |
| `just test` (ctest: core, widget and GPU suites, the GPU on llvmpipe) | **2590 / 2590 passed**, 162 s; the known flakes did not show |
| `just py-test` | **809 passed**, 2 skipped (26 in `test_spots.py`) |
| `just format-check` | clean |

## ADR 058 compared with the code

| ADR | Code | Status |
|---|---|---|
| §1 model: `Spot`, `SpotMode`, ids, counter, limits 64 / 0.001 to 0.10, defaults 0.02 / 0.5 / Heal | `include/Spots.h`, `DevelopState::spots` and `nextSpotId`, `validate`, `resetState` keeps the counter | matches |
| §2 stage after Lens, rung kept only when the pass runs, `sameAtTap` | `StageTable.h` row and `keepsRung` case, `stagesOf`, `sameAtTap`, `Stage::Spots = 2`, `ProgressStep::Spots` | matches; tested by `test_SpotsStage.cpp` (resume from Lens, from Denoise with the lens off, and from the source with neither) |
| §3 forward map through `brushFrameOf`; an unmapped position kept when the map fails | `spotsPlanFor` in `SpotRemoval.cpp`, resolved in the pixel and photograph `planFor` overloads | matches |
| §4 and the step-2 amendment: sequential spots, bilinear sampling, smoothstep weight, paired heal ring 1 to 1.5 radii, edge rules, alpha, feather 0 | `applySpots` | matches; within one spot the pass writes to a scratch buffer and copies it back afterwards, so each spot reads the image as it was before it, as the amendment says |
| §5 regions: the pass has the whole frame | no change needed; tested by "A region render with spots is the crop of the whole render" | matches |
| §6 GPU: read back, run on the host and upload, only when the list is not empty | `spotsOnGpu` | matches; nothing is read back without spots (tested) |
| §7 and the step-4 and step-5 amendments: interaction | `SpotEditing`, `SpotOverlay`, `SpotsPanel`, `MainWindow` | matches the amendments |
| §8 and the step-1 amendment: sidecar v3, state JSON, never in settings JSON, copy/paste or presets, thumbnail keys | `Sidecar.cpp` (`readSpotsIn`, `setSpots`, `isSpotProperty`, `hasActiveKeys`), `SettingsJson.cpp`, `SpotCodec`, `ThumbnailCache`, `SnapshotThumbnails` | matches; frozen v3 fixtures exist |
| §9 and the step-6 amendment: CLI count, Python | `InfoCommand.cpp`, `BindPhoto.cpp`, `BindSettings.cpp`, stubs | matches |
| Amendments of ADRs 009, 045, 048, 050 and 051 | 009, 045 and 050 in commit 38a4e21; 048 and 051 in the working tree | present |

## Frames and mapping in both directions

- **Render (sensor → corrected).** `spotsPlanFor` maps both centres through `correctedFrom` on
  `brushFrameOf(lens)`, which keeps only distortion, centre, aspect and fill. The radius is not
  mapped. With no distortion the map is the identity.
- **Display (sensor → corrected → widget).** `MaskViewMapping::correctedFromSensor` uses the full
  `LensCorrection`. Its result is the same as the render's, because `correctedFrom` reads only the
  distortion table, centre, aspect and fill, and returns the identity when the table is empty. It
  also falls back to the unmapped point where the map fails, as the render does. The only
  difference is that the overlay keeps doubles where the plan narrows to float, which is far below
  a pixel. "A spot is shown where the render puts it" holds this.
- **Pointer (widget → corrected → sensor).** This goes through the existing `sensorFrom` inverse.
  A drag is always worked out from the spot as it was at the press, and an end that does not move
  is copied bit for bit, so a drag never drifts through repeated round trips.
- **Metric.** Clamping and hit tests use the corrected frame's long-edge metric, where circles are
  circles. Since the corrected frame keeps the source's size (ADR 050 §3), a radius in long-edge
  units is the same number in both frames.

## The stage

- The CPU case `applySpots(std::move(pixels).take(), …)` hands over an owned buffer, clones a
  borrowed float rung, and converts a borrowed `RgbaU16` source when Denoise and Lens collapse.
  That last case is tested.
- Progress weights (`spotLoopWeights`) list the loops in the same order as `forEachRowBand` runs
  them: the ring and then the disc for Heal, the disc alone for Clone, with empty boxes skipped in
  both. Cancellation is tested on both the CPU and the GPU.
- The bits do not depend on the number of row bands: the ring sums are reduced row by row, in row
  order (tested).
- A Heal offset can drive pixels below zero in linear light. That is harmless downstream, because
  Presence's log-luminance goes through `boundedLuminance` first.

## Undo, snapshots and the sidecar

- One gesture is one history step. The words come from `describeChange` (core) and `wordSpots`
  (app): Add, Remove, Move, Resize, Feather, mode, Edit, `%n spot changes`, and `%n changes` when
  masks or settings changed as well. Undo, redo and history navigation drop a gesture under way
  through `abandonOverlayDrags`.
- Snapshots store spots through `stateToJson` ("A snapshot keeps its spots" in `test_Snapshots.cpp`).
  Reset All clears them and keeps the counter, and its question counts them.
- The sidecar writes `arraw:spots` and `arraw:nextSpotId` only when there are spots or the counter
  is above 1. A rewrite is byte-stable. The other RDF spellings read back the same spots. Damage is
  repaired and reported. A newer sidecar's spots are read, and that sidecar is not written back.
- The step-1 review's N1 (bump the thumbnail revision) is **not needed**:
  - A photograph without spots gets the same key and the same pixels as before.
  - A photograph with spots gets a key it never had before, because the spots' JSON is part of it.
  - So no older cache entry can match a render that now differs, and that holds for the released
    0.4.3 build sharing the cache too.

## GUI compared with `old`'s interaction (as the plan describes it)

Kept: click to place with an automatic source, solid destination and dashed source circles with a
dashed link, a dot at each centre, live handle drags, one undo step per release, a Spots tab with
"Spot N" rows and Delete, and `Q`. Added, as the plan asked: radius, feather, mode, a brighter
selected spot, and `[` / `]`.

These differ from `old` on purpose and are recorded in the step-4 and step-5 amendments. They are
the ones to look at by hand:

1. **A spot is placed on release, and a drag from empty picture pans.** `old` placed a spot on the
   press.
2. **The whole destination disc is a drag target (Body), and so is the whole source disc
   (Source).** `old` hit-tested only the dots (`hitTestSpot`), so a click inside an existing circle
   placed a new spot. Now dust that lies inside or very near an existing spot's circle cannot be
   clicked directly: the click grabs the existing spot. The user has to place the new spot beside
   it and drag it in, or shrink the first spot. This is the deviation most likely to be felt on a
   dusty sky. The step-4 amendment calls it a one-line reversal in `spotAt`.
3. Dots are 5 px instead of 8 px, and their reach is scaled down on small discs.

## Tests

Coverage is broad and aimed at the right places:
- model, JSON and sidecar round trips and damage;
- the pass's numbers: feather, half-pixel offsets, heal on a gradient, rings cut by the frame
  edge, order dependence, scale agreement, band independence;
- the stage: no-op equivalence, rungs and resumes, regions, `sameAtTap`, progress;
- GPU and CPU parity;
- editing geometry: lens, rotation and mirroring, clamping, a random-gesture fuzz;
- the overlay, the panel and window behaviour;
- end to end: the CLI (also with a lens and `--snapshot`), the export queue, both kinds of
  thumbnail, and Python against the CLI bit for bit;
- digest matrices extended without breaking the older prefixes.

The gaps the step-5 review listed are still open (finding 6 there): no window test checks M → Q →
key or Q → M → key, and none checks the O key and the Overlay button against each other.

## Findings (none blocking)

1. **The plan is stale in places** (`docs/ideas/spots-plan.md`). It says the ADR holds, but a reader
   will still trip over these lines:
   - "Spots whose source falls outside the frame are … refused by `validate`". `validate` refuses
     only centres outside [0, 1]; keeping the disc inside is the app's job (step-4 amendment).
   - "a box-filtered ring, so cost is O(radius)". The ring is not box-filtered, and the cost is
     O(radius²) (step-2 amendment).
   - The history labels "Add spot", "Move spot", "Delete spot" are now "Add Spot N", "Move Spot N",
     "Remove Spot N".
   - "Auto-source: … to the left if that leaves the frame". It now tries right, left, below and
     above, preferring a disc inside the crop.

   Suggested fix: correct these lines, or add a note under Design that the step amendments in ADR
   058 replace them.
2. **Carried-over nits that are still open**:
   - `SpotOverlay::dragged_` is written and never read (`SpotOverlay.h:199`, `.cpp:299`).
   - `Sidecar.cpp:1823` still says "A version 2 file keeps its marker"; it now means "version 2 or
     later".
   - `tests/test_Spots.cpp:232` builds its look with `lookOf(photo, sourceState.settings)`, which
     cannot carry spots, so that half of the check proves nothing.
   - Several private fields and helpers have no `///` brief (`SpotOverlay.h`, `SpotsPanel.h`,
     helpers in `SpotRemoval.cpp` and `SpotEditing.cpp`).
3. **Hidden marks still take edits.** With the marks hidden by `O`, Delete, Backspace, `[` and `]`
   still edit the selected spot, which the user cannot see. That goes against amendment 5.2's own
   reason ("no one edits what they cannot see"). This is the step-5 review's finding 3, and it
   needs a decision: make the keys show the marks first, or document the current behaviour in
   `keybindings.md`.
4. **Duplicated key code.** The "spots JSON with the smallest counter" block is the same in
   `ThumbnailCache.cpp` and `SnapshotThumbnails.cpp`. It mirrors the existing mask block, so it is
   consistent, but a shared helper would keep the two keys from drifting apart.
5. **`keybindings.md`** lists Space (hold) among the window-level shortcuts of the spot mode, but the
   overlay handles it and needs the focus to do so. The mask section has the same inaccuracy.
6. **Commit message.** The step-1 review asked that the message say `applyStateJson` now always
   validates. Since `todo.md` says nothing is committed yet, put it in the commit.

## Still needs a hand check (plan step 7)

On real dusty Canon 80D raws (f/8 to f/16 skies and walls), in the GUI and in export:

1. **Heal and Clone quality.**
   - Seams on gradients and near vignetted corners.
   - Whether the low-frequency match is enough, or Poisson is needed (ADR 058's upgrade path).
   - Texture and noise mismatch inside a healed disc: the bilinear source is slightly smoother.
2. **Lens corrections on and off.**
   - Toggle with spots placed: they must stay on their dust.
   - The overlay circles must sit exactly on the rendered patches.
   - The size change from the fill scale should be negligible.
3. **Preview, export and thumbnails agree.**
   - Fit zoom, 100 % and coarse pyramid levels.
   - The smallest radius (0.001) on a 1500 px level.
   - Film-strip and snapshot thumbnails.
4. **The defaults.** Radius 0.02 (about 120 px at 24 MP), feather 0.5, Heal, and the slider's log
   scale. The ADR expects these may move.
5. **Interaction compared with `old`.**
   - Placing on release, and panning by a drag from empty picture.
   - The Body and Source disc targets that block a click inside an existing circle (above).
   - The dot size and its reach.
   - The automatic source on rotated, mirrored and cropped photographs: it is chosen in screen
     directions, and the source handle may lie outside the crop.
   - Q, Esc, O, Delete, `[` / `]`, and the panel sliders acting on the selected spot.
6. **Responsiveness.**
   - Dragging a spot at 24 MP on the CPU: a clone of the Lens rung plus the pass and the chain on
     each move.
   - The same on a **hardware GPU**: about 0.4 s per read-back and upload on llvmpipe, and never
     measured on hardware (`[.spotsbench]`).
   - Memory with the Denoise, Lens and Spots float rungs all resident, about 384 MB each at 24 MP.
7. **Order.** Deleting or moving an earlier spot that a later one cloned from: the result should be
   understandable.
8. **Persistence across builds.**
   - Undo, redo, snapshots and Reset All on real files.
   - The released 0.4.3 RPM opening a version-3 sidecar: it should report `NewerSettingsVersion`
     and refuse to write.
9. **Output parity.** The CLI and Python exports of the same sidecar should match the GUI export.
