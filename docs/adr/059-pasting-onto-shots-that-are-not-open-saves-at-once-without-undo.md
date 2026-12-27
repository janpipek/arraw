# Pasting onto shots that are not open saves at once, without undo

Status: accepted, 2026-12-08; implemented: the library (`arraw::pasteToSidecar`) and the app
(film strip menu, `PasteWriter`). The plan is [filmstrip-copy-paste-plan.md](../ideas/filmstrip-copy-paste-plan.md).

## Context

[ADR 022](022-an-edit-is-begun-updated-and-committed-as-one-step.md) makes edits history steps of a session, and
[ADR 030](030-a-session-saves-develop-edits-and-marks-separately.md) has develop settings
reach a sidecar only through a session's Save. A session exists only for the open photograph. The
film strip's Paste Settings acts on a selection, so most targets have no session; the todo's earlier
wording ("one history step per shot") has nothing to hold such steps.

## Decision

1. The open photograph takes a paste as a session step (`EditOrigin::Paste`), unsaved until Save, as
   Edit > Paste Settings does.
2. Every other target is pasted by `arraw::pasteToSidecar` (`include/SidecarPaste.h`): open the
   document, carry the look with `withLook`, save through a throw-away `EditSession`, so the lens
   record, the saved base and "no marks written" are the Save's own. No history; nothing is written
   when nothing changes, so a shot without a sidecar keeps having none.
3. There is no undo. Therefore the GUI always confirms when a target is not the open photograph,
   saying that the saved settings are overwritten and that it cannot be undone. No "don't ask
   again".
4. The GUI writes on a single FIFO thread, one result per shot and one summary per batch; its
   destructor carries out what is queued. Own writes are noted to the folder watcher; a result for
   a photograph opened meanwhile goes through the external-change path.
5. The lens database guard: the library refuses per shot without a database
   (`SidecarPasteStatus::LensDatabaseNeeded`); the GUI refuses the whole paste while the database
   loads.

## Consequences

A paste onto a selection is durable at once; a mistake is mended by pasting again or from snapshots
made before. The CLI and Python can offer the same operation from the library. Exports of those
shots (`fromSaved`) see the paste immediately. No change to the sidecar format or its version.

## Rejected

- Opening a session per target and keeping its history: lost on switch, and history is not in the
  sidecar.
- A sidecar-stored undo: a format change, with the cost of [ADR 051](051-the-sidecar-is-versioned-as-a-whole-and-old-versions-are-read-forever.md).
- Writing on the GUI thread: over the budget of [ADR 043](043-the-gui-thread-never-decodes.md)
  for a selection of a shoot.
- A "don't ask again" switch: there is no undo to fall back on.

## Amendment: deleting the settings of shots, and Copy Path (2026-12-27)

The film strip's context menu gains **Delete Settings…** beside Copy and Paste Settings, which uses
the same machinery, and **Copy Path**.

1. **Two scopes, asked in the confirmation.** *Active settings only* (the default) removes the
   develop state: the settings, masks and spots. *Everything arraw wrote* also removes every
   snapshot, the saved base and the negative (demosaic and lens). Rating, colour label and all
   foreign content (`crs:`, other namespaces, unknown elements and unknown `arraw:` keys) always
   stay. The operation is `arraw::deleteDevelopSettings` (`include/Sidecar.h`), under the
   sidecar's lock like every writer; a sidecar of a newer version is refused.
2. **The result is "no recorded state", not an explicit default state.** `arraw:activeStatePresent`
   is `False` (ADR 056) and every setting key goes, so the photograph reads as unedited and
   starts from what its kind does (`defaultStateFor`, for instance the Original crop aspect of a
   RAW), exactly like a shot with no sidecar. An explicit default would freeze the defaults of
   today into the file.
3. **The counters go with the state.** `arraw:nextLocalAdjustmentId` and `arraw:nextSpotId` are
   removed even when snapshots stay. ADR 044 makes the counter part of the state, and a snapshot
   carries its own state and counters, which a restore replaces whole; no id of a removed mask is
   held by anything that remains. (The reader ignores the counters of a file that records no state
   anyway, so keeping them would be dead text.)
4. **A sidecar that holds nothing else is deleted.** When nothing is left but `arraw:version` and
   the marker (no marks, no foreign content, no unknown `arraw:` key), the file is removed
   instead of being left as a husk. A sidecar with none of what the scope removes, or none at
   all, is not touched (and gets no backup).
5. **A backup in the trash precedes every change.** The app copies the sidecar to a fresh
   temporary directory under the same file name and moves that copy to the trash
   (`QFile::moveToTrash`). When that fails the shot is not modified and is counted as failed in
   the summary. This replaces undo, which a write to a shot that is not open does not have
   (decision 3).
6. **The open photograph is done at once, not through the writer.** The file is changed on the
   GUI thread (one file, and the session must not save between the deletion and the reload) and
   the session is then replaced by what the sidecar holds, as an external change that discards
   unsaved edits. The question says so when edits are unsaved. Its history and snapshot list are
   those of the new session. The other shots go through the same FIFO writer as a paste.
7. **Copy Path** copies the absolute paths of the primary files, with the system's separators, one
   per line, to the clipboard; the strip does it alone, no window involved.
