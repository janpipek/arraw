# Review: spots, plan step 1 (the model), round 2

Reviewer: claude-opus-5-5, 2026-12-02
Against: ADR 058 (§1, §8, amendment), `docs/ideas/spots-plan.md` step 1, the step-1 spec, and
round 1 (`claude-opus-5-5_2026-12-02_spots-step-1-model-round-1.md`).
Verdict: **approve** (nothing blocks)

## Verification run

- `ARRAW_BUILD_PREFIX=container- just build`: clean.
- `arraw-tests`: 1960 cases pass. `arraw-widget-tests`: 341 cases pass. Neither known flake showed
  up.
- `just format-check`: clean.

## B1 from round 1: fixed

`src/core/Sidecar.cpp` now calls `stripIndentation(dom)` just before
`dom.toByteArray(serializationIndent)`. This is the only place a sidecar is serialized, so every
write goes through it. The function removes whitespace-only text nodes, but only in elements that
have at least one element child. Qt's indentation is then the only layout in the file, and a
rewrite gives the same bytes. Text-only elements are left alone, so field values and the
snapshots' JSON are never changed.

The test "Rewriting the same photograph keeps the document byte for byte" is back to an exact
comparison. It covers masks only, spots only, and both, over five writes, and then reads the state
back. The whitespace-blind `withoutIndentation` helper and its `<regex>` include are gone. This is
round 1's option 2.

The engineer's reasoning for not taking option 1 is sound. Removing only the sibling before the
element would leave the first rewrite of a fresh file laid out differently from later ones.

## Non-blocking

### N1. Stripping also changes foreign mixed content

`stripIndentation` works on the whole document. It drops whitespace-only text from any element
that has element children, including another tool's `rdf:parseType="Literal"` values or
`xml:space="preserve"` content. In those, whitespace between elements is part of the value (for
example `<b>x</b> <i>y</i>` becomes `xy`). This is very rare in XMP, and round 1 already said this
trade-off was acceptable.

If it matters later, here are two ways to handle it:

- skip subtrees under `rdf:parseType="Literal"` or `xml:space="preserve"`;
- limit the stripping to the `rdf:Description` elements arraw edits.

### N2. The snapshot size check counts whitespace twice

`checkSubtreeSize` → `serializedBytes` measures the snapshot list before `stripIndentation` runs.
For a list read from a file, that DOM still holds the file's whitespace nodes, and `save` then adds
its own indentation on top. The measured size is therefore a little larger than what gets written.
This is conservative: the check can only refuse too early, never let too much through. The excess
is a few bytes per line, small next to the base64 thumbnails.

Two fixes, either one works:

- strip the list subtree before measuring it;
- measure with indent -1.

This comes from the uncommitted indent work, not from spots.

### Round-1 items still open (none of them block)

None of these were asked for in this round. Carry them into step 2 or into the commit message:

- **Round 1 N1.** When spots start to render in step 3, bump the thumbnail revision (both
  `snapshotThumbnailRevision` and the key in `ThumbnailCache`).
- **Round 1 N2.** `src/core/Sidecar.cpp:1823` still says "A version 2 file keeps its marker". It
  now means "version 2 or later".
- **Round 1 N3.** The JSON reader accepts the flat XMP field names, and its messages name them.
- **Round 1 N4.** A spot dropped as a duplicate still reports its clamps and ignored fields first.
- **Round 1 N5.**
  - `tests/test_Spots.cpp:232` uses `lookOf(photo, sourceState.settings)`, which cannot carry
    spots, so that half of the check proves nothing.
  - `<cmath>` and `<cstddef>` are still missing from `tests/test_Spots.cpp`.
  - The dropped-entry test does not check the drop reasons.
- **Round 1 N6.** `applyStateJson` now always validates. Mention this in the commit message.

## Deviations reported by the engineer

- The whitespace-only nodes are stripped before serializing, instead of removing the sibling before
  the element in `remove()`: **accepted**. See B1 above.
- Text nodes in elements with no element child are left alone: **accepted**. This is needed so that
  values are never altered.

## Checked and fine (unchanged since round 1)

- Model:
  - `Spot`, `validate`, `normalised` and `validate(DevelopState)` follow the spec.
  - Spots live in the sensor frame, and the radius is in long-edge units, so it does not depend on
    scale.
- Codec:
  - float-first clamping, checked at the 0.001 and 0.1 boundaries;
  - the 64-spot cap, the id range and the counter repair;
  - notices appended at the end of the enum.
- State JSON:
  - spots are always written;
  - the early return in `applyStateJson` is gone;
  - `settingsToJson` never carries spots.
- XMP:
  - all three RDF spellings read;
  - the unknown-key exclusions, `hasActiveKeys`, and the newer-version refusal behave as specced;
  - the version follows `sidecarVersion`.
- Thumbnail keys:
  - the counter is normalised;
  - nothing is added when there are no spots;
  - the order of the spots matters.
- Fixtures:
  - the v3 fixture is in place;
  - the v1 and v2 fixtures are untouched.
- Code style:
  - `ProcessingPlan` and the render digests are untouched;
  - the code follows CLAUDE.md for includes, `///` briefs and the `arraw` namespace.
