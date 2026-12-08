# Review: film strip Copy Settings… / Paste Settings

Reviewer: Claude Opus 5.5, 2026-12-08. Scope: the uncommitted changes on `main` (git diff and the new
files), checked against the decided spec, `docs/ideas/filmstrip-copy-paste-plan.md` and ADR 059.
No production code was changed.

Verification: `ARRAW_BUILD_PREFIX=container- just build` is up to date. `arraw-tests "[paste]"`
passes (15 cases, 77 assertions). `arraw-widget-tests "[filmstrip],[copy]"` passes (42 cases,
403 assertions). `just format-check` is clean.

## Verdict

**Ready to commit.** I found no correctness bug. Every decided point is met:

- **No undo, always confirm:** non-open shots get no undo, and a confirmation is shown whenever any
  target isn't the open shot. This also matches the user's latest instruction ("make no undo and
  just let us confirm").
- **Open shot:** it takes the paste as one `EditOrigin::Paste` step and stays unsaved until Save.
- **Marks:** they are kept, because the write goes through `EditSession::save`, which writes
  `MarkChanges{}`.
- **Lens guard:** it is applied twice, once in the library and once in the window.
- **Failures:** they are counted, and one summary goes on the status line with a tooltip.
- **Shared clipboard:** the strip uses the same `clipboard_` through `chooseCopy`.

The remaining items are test gaps and small hardening.

## Findings (most severe first)

### Medium

1. **The plan's lens window tests (items 11 and 12) are missing.**
   - The window guard in `MainWindow::pasteSettingsOntoShots` has no test. That guard refuses the
     whole paste while `lensDatabase_` is null and the clipboard carries lens corrections that are
     on.
   - Nothing checks that the guard is reached before the confirmation.
   - The library side is covered (`test_SidecarPaste.cpp`, `[lensfun]`). The window path isn't,
     and it is the one a user will hit at startup.
   - Suggestion: add them to `test_MainWindowLens.cpp` as the plan says. Use a decoder or lens
     source that never finishes loading, then check that `asked == 0` and no sidecar was written.

2. **No test for a shot that becomes the open one while its batch is still running** (plan
   decision 8).
   - In `pasteWriteLanded`, the branch that calls `sidecarChangedOnDisk` for a written shot that
     is now open has no test.
   - If it is wrong, the open session would show stale settings over a sidecar that has already
     changed. A later Save would then silently undo the paste on that shot.
   - Suggestion: hold the writer with `PasteWriter::setBeforeWriteHook`. The writer is private, so
     a small window seam would do, or test it through a slow lock. Then open the target, release
     the writer, and check that the panel shows the pasted value.

3. **The confirmation's default button is Paste, for an action that cannot be undone** (plan open
   point 1).
   - This is the plan's chosen default and it matches Reset All. However, Reset All can be undone
     and this can't.
   - Pressing Enter by reflex overwrites a whole selection of sidecars.
   - Options:
     - (a) Keep Paste as the default.
     - (b) Make Cancel the default. This is one line in `pasteSettingsOntoShots`.
     - (c) Keep Paste but list the sections with `setDetailedText` (open point 2), so the user sees
       what will be overwritten.
   - This is the user's call. I lean towards (b).

### Low

4. **After the question, the open shot is checked again by file name only.**
   - The re-check after `exec()` compares `toQString(open_->session.photo().path().filename())`
     with `openName`.
   - With subfolders listed, two shots can share a file name in different folders.
   - In practice the window can't switch shots while the dialog is modal, so this is
     belt-and-braces. Even so, it should compare the full path, as the plan's decision 7 does
     (`==` on the path). Keep the `std::filesystem::path` and compare it.

5. **A failure inside `guarded` on the open target leaves no tooltip detail.**
   - In this case `++batch.tally.failed` runs but nothing is added to `batch.details`. The tooltip
     then lists the other failures but not the open shot.
   - `guarded` presumably reports the exception itself, so this is cosmetic. Adding
     `batch.details << openName` would make it consistent.

6. **The lens-database refusal on the open shot after the question is unreachable as written.**
   - `pasteIntoSession` returning `!done` in the multi-shot path can happen only if
     `lensDatabase_` became null between the pre-check and now.
   - That can't happen: `lensDatabase_` only goes from null to set.
   - The code is harmless. Its "had not loaded" message just can't appear.

7. **The status line of ADR 059 is stale.** It says "the library part is implemented", but the GUI
   part is now in too. It should say "implemented".

8. **The report admits the unsaved-edit copy test is indirect.**
   - "Copy from the open shot includes its unsaved edits" makes its edit by pasting, not with a
     slider drag.
   - It still shows that `copySettingsFromShot` uses the session and not the sidecar. The saved
     exposure is 0.5, but 1.0 is copied.
   - The plan's case of a drag still under way (`finishPendingEdit`) is covered only by the main
     menu's existing tests. That's acceptable.

9. **There is no test that a paste refreshes the thumbnail.**
   - `noteSettingsSaved` invalidates the thumbnail, but no test checks it. A manual check was not
     done either.
   - A cheap widget assertion: the strip's thumbnail generation, or the invalidated set, changes
     for `b.dng` after the summary.

## Checked and fine

- **Open versus non-open split:**
  - The open target goes through `pasteIntoSession`, the same code as `pasteSettings()`, which
    was refactored with no change in behaviour.
  - If the open shot is the only target, the code calls `pasteSettings()` directly and asks no
    question.
  - Other targets go to `PasteWriter` and then to `arraw::pasteToSidecar`.
- **Refusing an open shot that can't be edited:** when the open target is not `editable()` or is
  in crop mode, the paste is refused before the question. Tested for crop.
- **Marks and the rest of the sidecar:**
  - The save writes `MarkChanges{}`.
  - Snapshots, the saved base and foreign namespaces are kept (`test_SidecarPaste.cpp`).
  - The window test checks that the rating and label survive.
- **No-op pastes:** when nothing changes, nothing is written, and a shot without a sidecar keeps
  having none.
- **Sidecar write failures:** a sidecar of a newer version, an unreadable file or a lock timeout
  each throw in the worker. The worker catches it and the shot is counted as failed; the rest
  carry on. Tested both in the library and in the window.
- **Threading:**
  - `PasteWriter` mirrors `SnapshotWriter`. Its destructor carries out the queue and stops
    delivering.
  - It is declared after the other workers and before `lensLoader_`, so it is joined before
    anything it reports to is destroyed.
  - `lensSource_` is declared earlier, so the `const LensDatabase*` in each job outlives the
    writer.
  - The batch number is stored before any result can land, because results are queued to the GUI
    thread.
- **Watcher:** each write is noted with its stamp, so the watcher doesn't treat it as an external
  change, and the thumbnail is invalidated.
- **Enabled state:**
  - `updatePasteAction` sets `filmStrip_->setPasteEnabled(clipboard_.has_value())`, so Copy from
    the main menu enables the strip's Paste as well.
  - The strip's Paste is enabled from the clipboard alone, as decided. Paste onto an open shot
    that can't be edited is a refusal, not a greyed-out item.
- **Copy target:** Copy Settings… uses the clicked shot (`clicked`), and Paste uses
  `contextTargets` (`primaries`).
- **Style:**
  - The code is C++20 and in the `arraw` and `arraw::app` namespaces.
  - Includes are grouped as CLAUDE.md asks: `"PasteWriter.h"` with quotes, `<SidecarPaste.h>`
    with angle brackets.
  - Comments are `///` briefs in the right form, and clang-format is clean.
- **The library is reusable:** `arraw::pasteToSidecar` is public and has no UI. Its comment states
  what it throws, that it blocks, and that there is no undo.
- **Docs:** `docs/todo.md` is reworded so it no longer promises a history step per shot. It records
  ADR 059 and the open "not yet" (CLI and Python).

## Suggested order before commit

1. Decide finding 3, the default button. It is a one-line change.
2. Add the two lens window tests (finding 1).
3. Optional: compare the full path (finding 4), fix the ADR status line (finding 7), and add a test
   for a shot opened mid-batch (finding 2).

## Follow-up (re-review of the fixes)

Reviewer: Claude Opus 5.5, 2026-12-08. Scope: the uncommitted fixes in `src/app/ui/MainWindow.{h,cpp}`,
`tests/test_MainWindowPasteShots.cpp`, `tests/test_MainWindowLens.cpp` and ADR 059. No production
code was changed.

Verification: `ARRAW_BUILD_PREFIX=container- just build` is up to date. `just test` passes all
2629 CTest cases. `arraw-widget-tests "[copy]"` passed 5 runs in a row (30 cases), so the new
timing-based tests show no flakiness here. The two strip lens tests ran and were not skipped for
lensfun. `just format-check` is clean.

| # | Finding | Status |
|---|---------|--------|
| 1 | Lens window tests | **Resolved.** One test pastes from the strip with the database loaded and checks `Matched` plus the fixture stamp. The other holds the database back and checks "still loading", `asked == 0` and no sidecar for `b.dng`. |
| 2 | Shot opened mid-batch | **Resolved.** `setPasteWriteHook` holds the writer. The test opens `b.dng`, releases the writer, and checks the panel goes from 1.0 to 0.5. The fixture's destructor clears `hold`, so a failed `REQUIRE` cannot hang the writer's join. |
| 3 | Default button | **Resolved, option (b).** Cancel is now both the default and the escape button. The test presses Return on the real dialog and checks the sidecar bytes are unchanged and no summary appears. |
| 4 | Re-check by file name | **Resolved in code.** It now compares the full `std::filesystem::path` and also checks `open_` first. There is no test, and I agree the case can't be told apart from a test (the dialog is modal). |
| 5 | Open-shot failure has no tooltip line | **Resolved.** The `carried` flag adds "could not be pasted" when `guarded` catches. It is untested, but the change is trivial. |
| 6 | "Database not loaded" branch for the open shot | **Accepted as is.** The fixer is right that my "null to set only" argument was incomplete. The branch is defensive, and the new comment says why. It counts as a failure with a detail line, not a silent skip. |
| 7 | ADR 059 status | **Resolved.** It now says the library and the app are implemented. |
| 8 | Unsaved-edit copy test | **Resolved.** The test drags the exposure `SettingSlider` (`editStarted`, `valueEdited`, `editFinished`), copies from the strip, and checks that `c.dng` holds 1.5 while `a.dng` on disk stays 0.5. |
| 9 | Thumbnail refresh | **Resolved.** The test waits for `b.dng`'s thumbnail, pastes, and waits for it to differ. |

### Regressions

I found none. Two notes, neither blocking:

- `setPasteWriteHook` is a public test seam on `MainWindow`, next to `setPastePrompts` and
  `setResetPrompts`. That matches the existing pattern.
- The thumbnail test has a fixed `qWait(500)` before it takes the "before" image. This guards against
  a thumbnail that is still being refined. It passed every run, but on a slow machine it is the
  likeliest test to flake. If it does, wait on the strip's generation counter instead.

### Still open

- The manual check in the real app has not been done. Copy Settings… on a shot that isn't open, then
  Paste onto three shots including the open one, and confirm. The two other thumbnails should
  refresh, and the open shot should show a Paste history step.

**Verdict: ready to commit** once that manual check is done.

## Follow-up 2: thumbnails

The bug: in the real app, pasted shots that aren't open never got a new thumbnail. The diagnosis was
a stale build, and no code was changed.

**The diagnosis is right.** I checked it myself by disassembling `MainWindow::pasteWriteLanded` in both
binaries:

| Binary | Built | What `pasteWriteLanded` calls |
|--------|-------|-------------------------------|
| `build/debug/arraw-ui` (the one the user ran) | 14:09:54 | `noteOwnWrite` (both overloads) and `showPasteSummary` only |
| `build/container-debug/arraw-ui` (current source) | 14:32:49 | the above, plus `FilmStrip::noteSettingsSaved` and `sidecarChangedOnDisk` |

Without `noteSettingsSaved`, nothing invalidates the worker's entry for a pasted shot. `noteOwnWrite`
also stops the folder watcher from refreshing it as an outside change. That matches what the user saw
exactly: the sidecars are correct, and the open shot and any clicked shot redraw through the live path.
The root cause is the missing call, and the current source has it at `MainWindow.cpp:2729`. Nothing is
masked.

**Regressions.** I found none.

- `noteSettingsSaved` just calls `ThumbnailWorker::invalidate`, the same path Save uses.
- For the open shot, `receiveThumbnail` still drops worker results for `live_`, so the live thumbnail wins.
- External sidecar changes still go through the watcher, and `noteOwnWrite` only suppresses our own stamp.

**Build and tests.** With `ARRAW_BUILD_PREFIX=container-`, the build had no work to do. ctest passed
2629 of 2629.

**Test adequacy: a weakness, not a blocker.** "A paste refreshes the thumbnail of the shot it wrote"
takes its "before" image after a fixed `qWait(500)`. The worker delivers the embedded preview first
(`embedded_`) and the developed thumbnail later (`developed_`). If the developed thumbnail lands more
than 500 ms in, "before" is the preview, and the later pre-paste developed image already satisfies
`thumbnail() != before`. On a slow machine, the test can then pass with the fix removed: a false pass,
not just a flake. The diagnosis reports 3 of 3 failures with the line removed on this machine. I did not
repeat that, because it needs a production edit.

Fix: before taking "before", wait for `ThumbnailWorker::pendingJobs() == 0`, or for the shot's
developed thumbnail.

**Still open.** Rebuild the host tree (`just build`) and repeat the manual check. If it still fails
after a rebuild, the next step is the instrumentation listed in the diagnosis.

**Verdict:** no code defect. Ready to commit once the manual check passes on a fresh build. Hardening
the `qWait(500)` is recommended.
