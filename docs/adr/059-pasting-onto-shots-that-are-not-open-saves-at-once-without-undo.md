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
