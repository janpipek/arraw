# Review: spots, plan step 1 (the model), round 1

Reviewer: claude-opus-5-5, 2026-12-02
Against: ADR 058 (§1, §8, amendment), `docs/ideas/spots-plan.md` step 1, the step-1 spec.
Verdict: **changes** (one blocking finding)

## Verification run

- `ARRAW_BUILD_PREFIX=container- just build`: clean.
- `arraw-tests`: 1960 cases pass. `arraw-widget-tests`: 341 cases pass. Neither known flake showed up.
- `just format-check`: clean.
- A scratch probe (outside the repo, linked against the built `libarraw.a`) wrote one state five
  times in a row with `writeSidecar` and printed the file size after each write. It is described
  under B1.

## Summary

The model, the validation, the codec, the JSON and XMP readers and writers, the diagnostics, the
thumbnail keys and the v3 fixture all follow the spec closely. These parts are correct:

- Spots are in the sensor frame, and the radius is in long-edge units, so it does not depend on
  scale.
- The float-first clamping is right, and the test for it checks the 0.001 and 0.1 boundaries.
- The early-return pitfall in `applyStateJson` is fixed by the split into two helpers, and a test
  covers it.
- The notices are appended at the end of the enum.
- The new fields are the last members of `DevelopState`.
- The frozen v1 and v2 fixtures are untouched. The version literals in the tests now follow
  `sidecarVersion`.

The tests are mostly real. Each reading rule is checked with notice counts.

One issue blocks: every save makes the file grow. The engineer reported it as a deviation and
then weakened the test so that it no longer catches it.

## Blocking

### B1. Every save grows the sidecar without bound, and spots make it grow faster. The test now hides this.

`src/core/Sidecar.cpp`, `setSpots` (and `setLocalAdjustments`) together with `setProperty(..., nullopt)`, and
`tests/test_SpotsSidecar.cpp` "Writing the same photograph twice gives the same document".

The file is parsed with `PreserveSpacingOnlyNodes` and written with `serializationIndent = 1`.
Removing `arraw:spots` or `arraw:localAdjustments` leaves the whitespace text node that stood
before it. The list is then appended again at the end, after that node. Each rewrite adds one more
blank, indented line per list. I measured this with the probe, writing the same state five times:

| state                | file size after each write, in bytes |
|----------------------|------------------------|
| masks only           | 4005 4008 4011 4014 4017 |
| spots only           | 3080 3083 3086 3089 3092 |
| masks + spots        | 4867 4874 4881 4888 4895 |

After five writes the `rdf:Description` starts with eight whitespace-only lines. The growth is
unbounded. Every slider release in the app rewrites the sidecar, so a photograph edited for a
while builds up hundreds of blank lines.

The root cause is in the uncommitted `serializationIndent` work, not in the spots code, and the
engineer diagnosed it correctly. Still:

- The spec (§9.3 and the §10 pitfall "`setSpots` removes before it appends, so a rewrite is
  byte-stable") requires identical bytes.
- This step adds a second list that grows on every save, and spots-only photographs now grow too.
- The test was changed to compare with the whitespace between tags removed (`withoutIndentation`).
  That turns a test that would catch the bug into one that cannot. Writing a third time would
  still pass it.

Fix options. The indent work is allowed to change, as long as it is not reverted. Option 1 is the
smallest change:

1. In the removal path of `setProperty` (or one helper used by `setLocalAdjustments` and
   `setSpots`), also remove the whitespace-only text sibling that comes right before the removed
   element. Then the append path gets the same indentation that Qt produces for a fresh file.
2. Before serializing, strip every whitespace-only text node under `home` (or under the whole
   document). Qt's indentation then rebuilds the layout every time. This is simpler and more
   robust, but it also normalises whitespace that other tools wrote between foreign elements. ADR
   051 promises the meaning of the document, not its bytes, so this is allowed.
3. Parse without `PreserveSpacingOnlyNodes`. This has the same effect as option 2, for the whole
   document, and may undo whatever the indent work wanted to keep. Check with whoever owns that
   work.

Whichever option you choose, restore the test to an exact byte comparison over at least three
writes, for masks, for spots, and for both together. The existing "A sidecar is indented, and
rewriting it adds no whitespace" test covers only global settings, which is why it did not catch
this.

## Non-blocking

### N1. The thumbnail keys count spots that the render does not draw yet

Files: `src/app/ThumbnailCache.cpp`, `src/core/SnapshotThumbnails.cpp`.

The key changes now when spots are added, but the picture does not change until step 3. In
practice no spots can exist before then, except in hand-made sidecars. Once step 3 renders spots,
a snapshot thumbnail stored under a spotted key today would be stale and still look current. Add
a note to step 3 to bump `snapshotThumbnailRevision` (and whatever plays that role in
`ThumbnailCache`) when spots start rendering, or bump it then as a matter of course.

### N2. A stale "version 2" comment

At `src/core/Sidecar.cpp:1806`, "A version 2 file keeps its marker as it is" now means "a file of
version 2 or later". Reword it, as the other "current version" edits did.

### N3. The JSON reader accepts the XMP field names, and its messages use them

File: `src/core/SettingsJson.cpp` `spotFieldsOf`, together with `SpotCodec` `knownKeys`.

- A JSON spot with `"destinationX": 0.9` is taken as a known field and wins over the
  `destination` pair, because the last field counts. It should be reported with
  `SpotFieldIgnored` instead.
- A JSON spot without `destination` is dropped with the message "'destinationX' is missing",
  which names a key the JSON format does not have.

This does no harm, but it is inconsistent. Either map the reasons back to the JSON names, or have
`spotFieldsOf` treat a flat key as unknown, for example by renaming it before it reaches the
codec.

### N4. A spot dropped as a duplicate still reports its other notices first

File: `src/core/SpotCodec.cpp`.

`readSpot` records `SpotFieldIgnored` and `SettingClamped` before `readSpots` checks for a
duplicate id. A spot that is later dropped as a duplicate therefore also reports clamps and
ignored fields. Do the duplicate check inside `readSpot`, just after the id is read: pass `seen`
in, or return the id first. Then a dropped spot reports only that it was dropped. The masks
codec may share this behaviour; if so, leave both as they are and keep them consistent.

### N5. Test quality

- `tests/test_Spots.cpp`, "A look leaves the target's spots and counter alone": the second half
  uses `lookOf(photo, sourceState.settings)`. That overload takes only `DevelopSettings`, so it
  cannot carry spots and the check proves nothing. Use `lookOf(const Photo&)` on a `Photo` that
  holds `stateWithSpots()`.
- `tests/test_Spots.cpp` uses `std::nextafter` and `std::size_t` without including `<cmath>` and
  `<cstddef>`. It works now only because other headers include them.
- `tests/test_SpotsJson.cpp`, "a spot that cannot be read is dropped": it counts 6 drops but never
  checks the reasons. One `describe` or value check per entry would pin each rule, for example
  that "mode not text" really produces "its mode is not text".

### N6. `applyStateJson` now always validates

Before, it returned without `validate(base)` when `localAdjustments` was absent. Now it always
validates. This is stricter, all tests pass and no known caller passes an invalid base, so it is
fine. Mention it in the commit message.

### N7. The fixture's second `li`

In `tests/fixtures/sidecars/v3/complete.xmp`, the second `li` puts several child elements on one
line. This follows the spec's snippet, not its parenthetical "one child element per line". Either
way is fine, and the mixed layout gives a little extra coverage of how the parser handles
spacing. The fixture is frozen now, so leave it as it is.

## Deviations reported by the engineer

- The byte-stability deviation is not accepted as it stands (see B1).
- `just format` ran over the whole tree, and nothing unrelated changed. Accepted.
- The clamp keys use the flat field names (`spots[p].destinationX` and so on). Accepted: they match
  the XMP field names and the codec.

## Checked and fine

- `validate(Spot)`, `normalised` and `validate(DevelopState)`: the messages, the order and the
  position/id wrapping are as specced.
- `resetState` keeps both counters.
- `readSpots`: the counter is raised above every kept id; a malformed `storedNext` reports
  `SettingMalformed`; the 64-spot cap; the id range from 1 to 4294967294.
- XMP: all three RDF spellings work, through the generalised `gatherFields` (strokes `nullptr`).
- `isSpotProperty` is in the unknown-key exclusions.
- `hasActiveKeys` counts the spot properties.
- A sidecar holding only spots records a state.
- A newer version is read and every write to it is refused, with the bytes left unchanged.
- State JSON: always written, one spot per line. `spotsToJson` is written on one line and
  validates first.
- `settingsToJson` never carries spots, and `settingsJsonVersion` is still 1.
- Thumbnail keys: the counter is normalised, nothing is added when there are no spots, and the
  order of the spots matters.
- Snapshots carry spots. A v2-era snapshot without the `spots` key reads as having no spots.
- Every `switch` over `Notice` (`DebugLog`, `StreamDiagnostics`, `describe`) is extended.
- Nothing in `ProcessingPlan` or the render digests changed.
- CLAUDE.md style: the include groups and quote styles, `///` briefs (nouns for types and fields,
  verbs for functions), `arraw` namespace.
