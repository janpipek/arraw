# Film strip Copy Settings… / Paste Settings — plan

Status: implemented, 2026-12-08. Answers `docs/todo.md`, "Film strip context menu, more operations"
(the Copy/Paste part). Decision record: ADR 059 (written in work package CORE, outline below).

## Decisions (user, 2026-12-08; not to be re-litigated)

| Question | Answer |
|---|---|
| What Copy Settings… acts on | The right-clicked shot only, never the selection |
| Where its look comes from | The open photograph's session if it is the open one (unsaved edits included, as Edit ▸ Copy Settings…); otherwise the shot's sidecar (`openPhoto`) |
| Copy dialog | The same `CopySettingsDialog`; remembered sections read and saved as `MainWindow::copySettings()` does; result into the one `clipboard_` |
| What Paste Settings acts on | `FilmStrip::contextTargets`: the selection if it holds the clicked shot, else the clicked shot |
| When Paste is disabled | When `clipboard_` is empty |
| How the look is carried | `withLook(const Photo&, …)` with the copied sections, so skip and lens rules are those of `pasteSettings()` |
| The open shot as a target | Through `open_->session`, exactly as `pasteSettings()`: one `EditOrigin::Paste` step, unsaved until Save |
| Other targets | No session: applied headlessly and the sidecar written at once (saved state), marks and everything outside the pasted sections kept |
| Undo for other targets | None (history is per session and not stored). Instead a confirmation, every time at least one target is not the open shot; no "don't ask again" |
| Failures | Skipped and counted; one summary on the status line |
| Main menu Copy/Paste | Unchanged, except that they share `clipboard_` with the strip |
| Library first | The headless "paste a look onto a photograph on disk" is a public, UI-free function in `include/` |

## Decisions made in this plan

1. **The library function is `arraw::pasteToSidecar`** in a new `include/SidecarPaste.h`. It opens
   the document (`openDocument`), carries the look (`withLook`), and saves through a throw-away
   `EditSession`. Reusing the session, rather than calling `writeSidecar` directly, gets the lens
   record (`recordLensMatch` inside `setState`), the saved base and its `SnapshotBaseMissing`
   retry, and "write no marks" (`MarkChanges{}`) for free, with the very code the open photograph's
   Save uses. Nothing new is written to the sidecar format; no sidecar version change.
2. **Disk writes for the other targets run off the GUI thread**, on a new single-thread FIFO worker
   `arraw::app::PasteWriter` (`src/app/PasteWriter.{h,cpp}`, in `arraw-app-core`), modelled on
   `SnapshotWriter`. Reason: ADR 043's own figures are 1–3 ms for `openPhoto` and 2–11 ms for a
   sidecar save per shot, and each write may wait up to `sidecarLockTimeoutMilliseconds` (2 s) for
   a lock. A selection of hundreds would freeze the window for seconds. Rejected: (a) writing on
   the GUI thread as the marks writer does (fine for a handful, not for a selection of a shoot);
   (b) `QtConcurrent` (the app's workers are `std::jthread`s without Qt signals, ADR 043);
   (c) adding a request kind to `SnapshotWriter` (couples two unrelated queues and their result
   types). The open shot's paste stays on the GUI thread (it is a session step, no disk write).
3. **The worker's destructor carries out every queued paste** and delivers nothing more, as
   `SnapshotWriter` does with structural writes: the user confirmed a durable change. Closing the
   window does not ask about pastes in flight; it waits (bounded: a few ms per shot, at most the
   lock timeout each).
4. **A sidecar is never written when nothing changes** (`SidecarPasteStatus::Unchanged`); a shot
   without a sidecar keeps having none.
5. **The lens database guard is applied twice.** In the library: with no database, a paste that
   would turn a correction on with no lens recorded is refused for that shot
   (`SidecarPasteStatus::LensDatabaseNeeded`, nothing written), the condition copied from
   `MainWindow::pasteSettings()`. In the window, before asking anything: while `lensDatabase_` is
   null and the clipboard would carry lens corrections that are on, the whole paste is refused with
   the message `pasteSettings()` already shows. So the library case does not occur from the GUI,
   but the CLI and Python are safe.
6. **The open target must be editable.** When the open photograph is a target and it is not
   `editable()` (still decoding, or a snapshot previewed) or the crop mode is on, the whole paste is
   refused with a status message, before the confirmation; nothing is written. Paste in the strip
   menu is enabled from `clipboard_` alone (as decided), so this is a refusal, not a disabled item.
7. **"The open shot"** is the target whose path equals `open_->session.photo().path()` (`==`, as
   `writeMarks` and `sidecarChangedOnDisk` compare). A companion open in the develop view has its
   own sidecar, so the shot's primary is then a headless target.
8. **A result for a shot that became the open one while the batch ran** (the user opened it after
   confirming) is handed to `sidecarChangedOnDisk`, which reloads a clean session or keeps unsaved
   edits and says so: the existing rule for a sidecar changed by another process.
9. **Only the target's own read is used.** The worker reads each sidecar when it reaches it, so a
   shot saved or re-marked after the confirmation is pasted onto its newest state. A write by
   another process between that read and the write (milliseconds) is overwritten in the fields arraw
   owns, exactly as a session's Save would; marks are never written.
10. **Diagnostics of the worker's reads are discarded** (`discardedDiagnostics()`), as nothing
    shows them; a failure is reported through the summary.
11. **No ADR-level change to the sidecar or the session.** An ADR is still warranted (ADR 059,
    below), because this is the first place develop settings reach a sidecar outside an open
    session's Save (ADR 030), and it fixes the no-undo/confirm policy and the threading.

## Work package CORE (library + tests + ADR)

### New header `include/SidecarPaste.h`

```cpp
#pragma once

#include <Diagnostics.h>
#include <Edits.h>
#include <EffectsSettings.h>
#include <SettingDescriptors.h>

#include <filesystem>
#include <span>
#include <vector>

namespace arraw {

class LensDatabase;

/// @brief What ::arraw::pasteToSidecar did to a photograph's sidecar.
enum class SidecarPasteStatus {
    Written,            ///< The sidecar holds the pasted settings now.
    Unchanged,          ///< The photograph had those settings already; nothing was written.
    LensDatabaseNeeded, ///< The paste would turn a lens correction on with no lens recorded and
                        ///< no database was given to record one; nothing was written.
};

/// @brief Outcome of pasting a look onto a photograph's sidecar.
struct SidecarPaste {
    /// @brief What was done.
    SidecarPasteStatus status = SidecarPasteStatus::Unchanged;

    /// @brief Chosen sections not carried in full, as ::arraw::AppliedLook::skipped; filled
    /// whatever the status.
    std::vector<CopySection> skipped;

    friend bool operator==(const SidecarPaste&, const SidecarPaste&) = default;
};

/// @brief Pastes chosen sections of a look onto a photograph that is not open, writing its
/// sidecar at once.
///
/// (Doxygen body, to be written in the house style, must say:)
/// - Opens the photograph with ::arraw::openDocument, carries the look with the overload of
///   ::arraw::withLook over a ::arraw::Photo, and saves as ::arraw::EditSession::save does: the
///   develop state, the negative and the saved base the sidecar had; no mark is written; snapshots,
///   foreign namespaces and everything else the file holds stay (::arraw::writeSidecar).
/// - So everything outside the chosen sections stays, local adjustments and spots included (no
///   copy section carries them), and the rules of ::arraw::withLook apply: skipped sections,
///   grain seeds, the geometry rules.
/// - The lens the corrections are found for is the photograph's own: when the paste turns a
///   correction on and none is recorded, it is matched in @p lensDatabase and recorded
///   (::arraw::recordLensMatch, ADR 050 section 6). Without a database such a paste is refused
///   with ::arraw::SidecarPasteStatus::LensDatabaseNeeded.
/// - Nothing is written when the state and negative come out as they were, so a photograph with no
///   sidecar keeps having none.
/// - No history: the change is saved, and cannot be undone (ADR 059).
/// - Blocking: reads the file's description and its sidecar and waits for the sidecar's lock, so
///   a GUI calls it off its interface thread. A write another process makes between the read and
///   the write is overwritten in the fields arraw owns, as a session's Save would overwrite it.
/// @param photo Path of the photograph.
/// @param look Settings to paste, and whether they came from a RAW.
/// @param sections Sections of @p look to paste, in any order.
/// @param lensDatabase Database to record the lens match in; null for none. Not owned.
/// @param log Where reading the photograph reports what a photographer should know.
/// @param entropy Where a new grain seed's bits come from; empty for `std::random_device`.
/// @return What was done, and the sections left out.
/// @throws std::runtime_error if the photograph cannot be opened (::arraw::openDocument) or its
/// sidecar cannot be written (::arraw::writeSidecar: not XMP, of a newer version, not writable);
/// ::arraw::SidecarLockTimeout if another writer holds the lock too long.
/// @throws std::invalid_argument as ::arraw::withLook (a section that cannot be copied, a value of
/// @p look that is not valid). In every case nothing was written.
[[nodiscard]] SidecarPaste pasteToSidecar(const std::filesystem::path& photo, const Look& look,
                                          std::span<const CopySection> sections,
                                          const LensDatabase* lensDatabase,
                                          DiagnosticLog& log = discardedDiagnostics(),
                                          const GrainEntropy& entropy = {});

} // namespace arraw
```

### `src/core/SidecarPaste.cpp`

Includes: own header; then `<EditSession.h>`, `<LensDatabase.h>`, `<Snapshots.h>`. Body:

```cpp
SidecarPaste pasteToSidecar(const std::filesystem::path& photo, const Look& look,
                            std::span<const CopySection> sections,
                            const LensDatabase* lensDatabase, DiagnosticLog& log,
                            const GrainEntropy& entropy) {
    OpenDocument document = openDocument(photo, log);
    const AppliedLook applied = withLook(document.photo, look, sections, entropy);
    SidecarPaste result{SidecarPasteStatus::Unchanged, applied.skipped};
    // As MainWindow::pasteSettings: with no database the lens could not be recorded.
    if (lensDatabase == nullptr && applied.negative.lens.any() && !applied.negative.lens.lens &&
        applied.negative != document.photo.negative()) {
        result.status = SidecarPasteStatus::LensDatabaseNeeded;
        return result;
    }
    EditSession session(std::move(document), lensDatabase);
    session.setState(applied.negative, applied.state, EditOrigin::Paste);
    if (!session.hasUnsavedChanges()) {
        return result;
    }
    session.save();
    result.status = SidecarPasteStatus::Written;
    return result;
}
```

Add `include/SidecarPaste.h` and `src/core/SidecarPaste.cpp` to the `arraw` library list in
`CMakeLists.txt`, next to `include/SnapshotWrites.h` / `src/core/SnapshotWrites.cpp` (~line 329).
Python and CLI bindings are **not** part of this work (see Follow-ups).

### Core tests: `tests/test_SidecarPaste.cpp` (in `arraw-tests`, tag `[sidecar][paste]`)

Use `test::TempDir`, the fixtures in `ARRAW_TEST_DATA_DIR` (`bayer-32x24.dng`,
`preview-32x24.dng`, `testcard-61x41-srgb8.png`, `lens-canon-32x24.dng`,
`sidecar-foreign.xmp`), `tests/support/LensFixtures.h` (`test::fixtureDatabase()`) and
`ARRAW_REQUIRE_LENSFUN_OR_SKIP()` for the lens cases. A fixed `GrainEntropy` where grain matters.

1. "Pasting onto a sidecar carries the chosen sections and keeps the rest": target with exposure
   1.0, contrast 20, rating 3, label Red, one mask, one spot; look with exposure 0.5 and contrast
   -10; sections `{Exposure}`. Status `Written`; `openPhoto` gives exposure 0.5, contrast 20, the
   same marks, mask and spot.
2. "A photograph without a sidecar gets one, with no marks": status `Written`, `readSidecar` has a
   state and default marks.
3. "Nothing changed is nothing written": look equal to the target in the chosen sections → status
   `Unchanged`; a target without a sidecar still has none (`!exists(sidecarPath(...))`); a target
   with one keeps its bytes.
4. "What does not cross is skipped and reported": look from a RAW with `WhiteBalance` and
   `Exposure` onto the PNG → `Written`, `skipped == {WhiteBalance}`, exposure carried.
5. "Snapshots and the saved base stay": target with two snapshots (`addSnapshot`) and a saved base
   (`writeSidecar(photo, base)`) → after the paste `readSidecar` lists the same snapshots and the
   same `savedBase`.
6. "Foreign content stays": copy `sidecar-foreign.xmp` next to the target as its sidecar → the
   `others` and `creatorTool` read back the same.
7. "The lens is the target's own, matched and recorded" (lensfun): look with distortion on and a
   *chosen* lens recorded (as in `test_MainWindowLens.cpp:454`), sections `{Lens}`, target
   `lens-canon-32x24.dng`, database `&test::fixtureDatabase()` → recorded lens origin `Matched`,
   database stamp `fixtureDatabase().stamp()`.
8. "Without a database a paste that needs one writes nothing": same with `nullptr` → status
   `LensDatabaseNeeded`, sidecar bytes unchanged (or still absent).
9. "A sidecar of a newer version is not written over": sidecar with `arraw:version="99"` → throws
   `std::runtime_error`; bytes unchanged.
10. "A file that is not a photograph throws": a text file named `x.dng` → `std::runtime_error`.
11. "A look that is not valid is refused before anything is written": `look.settings.tone.exposure`
    out of range (or a section not in `copyableSections`) → `std::invalid_argument`; nothing
    written.
12. "Grain turned on gets a seed, one already there is kept": two targets, one with a seed.

Add `test_SidecarPaste.cpp` to `arraw-tests` in `tests/CMakeLists.txt`.

### ADR 059 (write it in this package)

File: `docs/adr/059-pasting-onto-shots-that-are-not-open-saves-at-once-without-undo.md`.
Title: "Pasting onto shots that are not open saves at once, without undo". Outline:

- **Context.** ADR 022 makes edits history steps of a session, ADR 030 has develop settings
  reach a sidecar only through a session's Save; a session exists only for the open photograph.
  The film strip's Paste Settings acts on a selection; the todo's earlier wording ("one history
  step per shot") has no session to hold such steps.
- **Decision.**
  1. The open photograph takes a paste as a session step (`EditOrigin::Paste`), unsaved until
     Save, as Edit ▸ Paste Settings.
  2. Every other target is pasted by `arraw::pasteToSidecar` (`include/SidecarPaste.h`): open,
     `withLook`, save through a throw-away `EditSession`, so the lens record, the saved base and
     "no marks written" are the Save's own. No history; nothing written when nothing changes.
  3. No undo; therefore the GUI always confirms when a target is not the open photograph, saying
     the saved settings are overwritten and that it cannot be undone. No "don't ask again".
  4. The GUI writes on a single FIFO thread (`PasteWriter`), one result per shot, one summary per
     batch; its destructor carries out what is queued. Own writes are noted to the folder watcher;
     a result for a photograph opened meanwhile goes through the external-change path.
  5. The lens database guard: the library refuses per shot without a database; the GUI refuses the
     whole paste while the database loads.
- **Consequences.** A paste onto a selection is durable at once; a mistake is mended by pasting
  again or by snapshots made before. CLI and Python can offer the same operation from the library.
  Exports of those shots (`fromSaved`) see the paste immediately.
- **Rejected.** Opening a session per target and keeping its history (lost on switch; history is not
  in the sidecar); a sidecar-stored undo (format change, ADR 051 cost); writing on the GUI thread
  (ADR 043 budget); a "don't ask again" switch (no undo to fall back on).

### CORE done when

`ARRAW_BUILD_PREFIX=container- just build` passes, `arraw-tests` passes (known flakes aside,
see memory), `just format-check` is clean.

## Work package APP (UI + tests + docs/todo)

Depends on CORE.

### 1. `src/app/CopySections.{h,cpp}`: the batch summary (pure, testable without a window)

Add to the header (`#include <cstddef>`):

```cpp
/// @brief Counts of one paste onto several shots, for its summary.
struct PasteTally {
    std::size_t total = 0;     ///< Shots the paste was asked for, the open one included.
    std::size_t pasted = 0;    ///< Shots whose settings changed.
    std::size_t unchanged = 0; ///< Shots that had the settings already.
    std::size_t failed = 0;    ///< Shots that could not be read or written.
    std::size_t partial = 0;   ///< Shots that left out a chosen section.
    std::vector<CopySection> skipped; ///< Sections left out on some shot, in enumeration order, once each.
    QString openName; ///< File name of the open photograph when it was pasted onto, else empty.
};

/// @brief Words the summary of a paste onto several shots, in one line.
/// @param tally What the paste did.
/// @return The translated summary.
[[nodiscard]] QString pasteSummary(const PasteTally& tally);
```

The sentences, joined with one space, each only when its count is non-zero (the first always):

| Part | Text (`tr`, `%n` from the count named) |
|---|---|
| head, `pasted == total` | `"Pasted settings onto %n shot(s)."` (`total`) |
| head, otherwise | `"Pasted settings onto %1 of %n shot(s)."` (`total`, `%1` = `pasted`) |
| `unchanged` | `"%n already had them."` |
| `failed` | `"%n could not be changed."` |
| `partial`, `skipped == {WhiteBalance}` | `"White balance was not pasted onto %n shot(s): it does not cross between a RAW and another photograph."` |
| `partial`, otherwise | `"Not pasted onto %n shot(s), because it does not apply to them: %1."` (`%1` = `copySectionLabel`s joined by `", "`) |
| `openName` not empty | `"%1 is open and has them as unsaved edits."` |

Tests in `tests/test_CopySections.cpp` (`[app][copy]`): all pasted; some unchanged and failed;
white balance only; several sections; open name; check substrings that avoid the `(s)` plurals
(no translator is installed, so `%n shot(s)` stays literal).

### 2. `src/app/PasteWriter.{h,cpp}` (in `arraw-app-core`)

Copy the structure of `SnapshotWriter` (mutex, condition variable, deque, `std::jthread` declared
last, `running_`, hook). Public API:

```cpp
namespace arraw::app {

/// @brief Settings one batch pastes, shared by its shots.
struct PasteJob {
    /// @brief Settings to paste, and whether they came from a RAW.
    Look look;
    /// @brief Sections to paste.
    std::vector<CopySection> sections;
    /// @brief Database to record lens matches in; null for none. Not owned; outlives the writer.
    const LensDatabase* lensDatabase = nullptr;
};

/// @brief Result of pasting onto one shot.
struct PasteWriteResult {
    /// @brief Number ::arraw::app::PasteWriter::submit gave the batch.
    std::uint64_t batch = 0;
    /// @brief Photograph pasted onto.
    std::filesystem::path photo;
    /// @brief What the paste did; nothing when it failed.
    std::optional<SidecarPaste> outcome;
    /// @brief what() of the failure; empty when there was none.
    std::string error;
    /// @brief ::arraw::app::fileStamp of the sidecar right after a write; nothing without one.
    std::optional<std::int64_t> stamp;
};

/// @brief Thread that pastes settings onto shots that are not open, one at a time, in order (ADR 059).
class PasteWriter {
public:
    /// @param onResult Called on the writer thread once per shot, in submission order. Must not throw.
    explicit PasteWriter(std::function<void(PasteWriteResult)> onResult);
    /// @brief Stops delivering, carries out every queued shot, and joins.
    ~PasteWriter();
    PasteWriter(const PasteWriter&) = delete;
    PasteWriter& operator=(const PasteWriter&) = delete;
    PasteWriter(PasteWriter&&) = delete;
    PasteWriter& operator=(PasteWriter&&) = delete;

    /// @brief Queues a paste onto shots.
    /// @param photos Photographs to paste onto, in order.
    /// @param job What to paste.
    /// @return The batch's number, increasing by one per call.
    std::uint64_t submit(std::vector<std::filesystem::path> photos, PasteJob job);

    /// @brief Counts the shots queued or being pasted.
    [[nodiscard]] std::size_t pending() const;

    /// @brief Sets a function called on the writer thread before each shot; a seam for tests.
    void setBeforeWriteHook(std::function<void(const std::filesystem::path&)> hook);
};

} // namespace arraw::app
```

Per shot on the thread: call `pasteToSidecar(photo, job.look, job.sections, job.lensDatabase)`;
on `Written` set `stamp = fileStamp(sidecarPath(photo))`; catch `std::exception` into `error`.
Hold the job as `std::shared_ptr<const PasteJob>` per queued shot. Includes: `<SidecarPaste.h>`,
`<Edits.h>`; `"ShotModel.h"` for `fileStamp` in the `.cpp`.

Tests `tests/test_PasteWriter.cpp` (`arraw-tests`, `[app][paste]`), driving it without a window
as `test_SnapshotWriter.cpp` does: results in submission order and numbered per batch; a failing
shot (newer-version sidecar) does not stop the rest; `Unchanged` has no stamp, `Written` has one;
the destructor carries out what is queued (hold the hook, submit three, destroy, check all three
sidecars) and delivers nothing after destruction began.

Add both files to `arraw-app-core` in `CMakeLists.txt` (next to `SnapshotWriter`) and the test to
`arraw-tests`.

### 3. `FilmStrip` (`src/app/ui/FilmStrip.{h,cpp}`)

Header, public:

```cpp
/// @brief Sets whether the context menu offers Paste Settings.
/// @param enabled Whether settings are held to paste.
void setPasteEnabled(bool enabled) noexcept { pasteEnabled_ = enabled; }

/// @brief Tells whether the context menu offers Paste Settings.
[[nodiscard]] bool pasteEnabled() const noexcept { return pasteEnabled_; }
```

Signals (after `exportRequested`):

```cpp
/// @brief Asks for the settings of a shot to be copied.
/// @param primary Primary file of the shot the menu was opened on, whatever the selection.
void copySettingsRequested(const QString& primary);

/// @brief Asks for the settings held to be pasted onto shots.
/// @param primaries Primary files of the shots, the selection when the click was on it.
void pasteSettingsRequested(const QStringList& primaries);
```

Member: `bool pasteEnabled_ = false;` (doc comment: "Whether Paste Settings is offered").

`showContextMenu`: build `primaries` before the menu items (move the existing loop up). Order:
Rate ▸, Label ▸, separator, **Copy Settings…** (`filmStripCopySettingsAction`, emits
`copySettingsRequested(toQString(clicked))`), **Paste Settings**
(`filmStripPasteSettingsAction`, `setEnabled(pasteEnabled_)`, emits
`pasteSettingsRequested(primaries)`), separator, Show in File Manager, Export…, Export with
Preset ▸, separator, Refresh Folder.

Test in `tests/test_FilmStripNotice.cpp`, beside "Export is in the strip's context menu…", with
the same `chooseExport`-style timer helper generalised to an action text: "Copy and Paste
Settings are in the strip's context menu": Copy on an unselected shot while two others are
selected asks for the clicked shot only; Copy on a selected shot still asks for that one only;
Paste is disabled before `setPasteEnabled(true)` (triggering it emits nothing) and then asks for
the selection when the clicked shot is in it, else for the clicked shot.

### 4. `MainWindow` (`src/app/ui/MainWindow.{h,cpp}`)

**Test seam** (public, next to `ResetPrompts`):

```cpp
/// @brief The question pasteSettingsOntoShots asks, which a test may answer without a dialog.
///
/// A member left empty is the real dialog.
struct PastePrompts {
    /// Tells whether to paste; receives the number of targets that are not open, and the file
    /// name of the open photograph when it is a target too (else empty).
    std::function<bool(std::size_t others, const QString& openName)> confirm;
};

/// @brief Replaces the dialog of pasteSettingsOntoShots; for tests.
void setPastePrompts(PastePrompts prompts) { pastePrompts_ = std::move(prompts); }
```

**Private slots/methods** (doc comments in house style):

- `void copySettingsFromShot(const QString& primary);` — Copy Settings… of the strip.
- `void pasteSettingsOntoShots(const QStringList& primaries);` — Paste Settings of the strip.
- `void chooseCopy(const Look& look);` — the dialog and clipboard part of `copySettings()`.
- `struct SessionPaste { bool done = false; bool changed = false; std::vector<CopySection> skipped; };`
  and `SessionPaste pasteIntoSession();` — the body of `pasteSettings()` without its messages;
  `done` is false when it stopped for the lens database. Precondition: `clipboard_`, `editable()`,
  not the crop mode.
- `void pasteWriteLanded(const PasteWriteResult& result);` — on the GUI thread.
- `void showPasteSummary(std::uint64_t batch);`

**Members**:

```cpp
/// @brief What one paste onto shots has done so far.
struct PasteBatch {
    PasteTally tally;          ///< Counts for the summary.
    std::size_t owed = 0;      ///< Results the writer still owes.
    QStringList details;       ///< Failures, for the summary's tooltip.
};
std::map<std::uint64_t, PasteBatch> pasteBatches_; ///< Batches the writer has not finished, by number.
PastePrompts pastePrompts_;                         ///< Answer that replaces the paste question.
PasteWriter pasteWriter_; ///< declared after snapshotWriter_ and before lensLoader_ (see their comments)
```

Construct `pasteWriter_` in the initialiser list like `snapshotWriter_`:
`pasteWriter_([this](PasteWriteResult result) { QMetaObject::invokeMethod(this, [this, result =
std::move(result)] { pasteWriteLanded(result); }, Qt::QueuedConnection); })`.

**Refactors (behaviour unchanged):**

- `copySettings()`: `if (!editable()) return; guarded([this] { developPanel_->finishPendingEdit();
  chooseCopy(lookOf(open_->session.photo())); });`
- `chooseCopy(look)`: the existing `QSettings saved; CopySettingsDialog dialog(restoreCopySections(saved),
  look.fromRaw, this); … saveCopySections(dialog.remembered(), store); clipboard_ = SettingsClipboard{look,
  dialog.sections()}; updatePasteAction();`
- `pasteSettings()`: keep its guard; inside `guarded`, `const SessionPaste r = pasteIntoSession();`
  then, as today: `!r.done` → the lens-loading message (6000 ms); else `skippedMessage(r.skipped)`
  (8000 ms) or, when `!r.changed`, "Nothing to paste." (4000 ms).
- `updatePasteAction()`: also `filmStrip_->setPasteEnabled(clipboard_.has_value());`.
- `buildFilmStripDock()`: `connect(filmStrip_, &FilmStrip::copySettingsRequested, this,
  &MainWindow::copySettingsFromShot); connect(filmStrip_, &FilmStrip::pasteSettingsRequested, this,
  &MainWindow::pasteSettingsOntoShots);`

**`copySettingsFromShot(primary)`:**

1. `path` from `primary`. If `open_ && open_->session.photo().path() == path`: if `editable()`,
   call `copySettings()`; else `guarded([&]{ chooseCopy(lookOf(open_->session.photo())); })`
   (no pending edit exists without pixels). Return.
2. Otherwise `try { DebugDiagnostics log(debugLog_.diagnostics); const Photo photo =
   openPhoto(path, log); chooseCopy(lookOf(photo)); }` and on `std::exception` show
   `tr("Cannot read the settings of %1: %2").arg(file name, what())` on the status line, 8000 ms.

**`pasteSettingsOntoShots(primaries)`:**

1. Return if `!clipboard_` or `primaries` is empty. Convert to paths.
2. `isOpen(p)` = `open_ && open_->session.photo().path() == p`. Split into `openTarget` (bool)
   and `others` (in order).
3. If `openTarget` and (`!editable()` or `photoView_->isCropMode()`): status
   `tr("Settings cannot be pasted onto %1 now: it is loading, cropped or showing a snapshot.")`
   (file name), 6000 ms; return.
4. If `others` is empty: `pasteSettings()`; return. (Same behaviour and messages as the menu.)
5. Lens guard: if `lensDatabase_ == nullptr && clipboard_->look.fromRaw &&
   contains(clipboard_->sections, CopySection::Lens) && clipboard_->look.negative.lens.any()`:
   status `tr("The lens database is still loading; paste again once it has.")`, 6000 ms; return.
6. Confirm. With `pastePrompts_.confirm` call it with `(others.size(), openName)`; otherwise a
   `QMessageBox(QMessageBox::Question, tr("Paste Settings"), text, NoButton, this)`:
   - text: `tr("Paste settings onto %n shot(s)?", nullptr, total)` (`total` = all targets);
   - informative: `tr("This overwrites the saved settings of %n shot(s) in the copied sections and cannot be undone.", nullptr, others)`
     plus, when `openTarget`, `" " + tr("%1 is open: it takes them as an edit you can undo.").arg(openName)`;
   - buttons: `tr("Paste")` (`AcceptRole`, default) and `QMessageBox::Cancel` (escape).
   Cancel → return.
7. Re-check after the question (the window may have changed under it, as `resetAllSettings`
   does): `clipboard_` still held; if `openTarget`, the same path still open, `editable()` and
   not cropped, else the message of step 3 and return. Take a copy of `*clipboard_`.
8. `PasteBatch batch; batch.tally.total = total;` If `openTarget`: `guarded` around
   `pasteIntoSession()`; `done && changed` → `pasted++`, `done && !changed` → `unchanged++`,
   `!done` → `failed++` with detail `tr("%1: the lens database had not loaded").arg(openName)`;
   non-empty `skipped` → `partial++` and merge into `tally.skipped`; when changed, `tally.openName =
   openName`. (Exceptions from `guarded` show its usual box; count the open shot as failed.)
9. `const auto number = pasteWriter_.submit(others, PasteJob{copy.look, copy.sections,
   lensDatabase_});` `batch.owed = others.size();` store in `pasteBatches_`. Status
   `tr("Pasting settings onto %n shot(s)…", nullptr, others.size())` with no timeout.

**`pasteWriteLanded(result)`:**

1. Find the batch; ignore an unknown number.
2. No `outcome` → `failed++`, detail `"%1: %2"` (file name, error).
   `LensDatabaseNeeded` → `failed++`, detail as in step 8.
   `Written` → `pasted++`; `filmStrip_->noteOwnWrite(result.photo, *result.stamp)` (when there
   is a stamp, else the overload without one), `filmStrip_->noteSettingsSaved(result.photo)`; and
   if the photograph is open now (`open_ && open_->session.photo().path() == result.photo`), call
   `sidecarChangedOnDisk(toQString(result.photo))`.
   `Unchanged` → `unchanged++`.
   Any non-empty `skipped` → `partial++`, merge sections (keep enumeration order, unique).
3. `--owed`; at zero `showPasteSummary(number)` and erase.

**`showPasteSummary`:** `statusLine_->showMessage(pasteSummary(tally), failed > 0 ? 12000 :
8000, details joined by '\n', at most 8 lines then tr("… and %n more", nullptr, rest))`.

Main-menu Copy/Paste: no other change.

### 5. App tests

New `tests/test_MainWindowPasteShots.cpp` in `arraw-widget-tests` (tag `[app][window][copy][filmstrip]`),
fixture modelled on `Window` in `test_MainWindowCopy.cpp` with three shots `a.dng`, `b.dng`,
`c.dng` (a open), each with its own exposure, b with rating 4 and label Green. Drive the strip by
emitting its signals (as `test_MainWindowExport.cpp` emits `exportRequested`); answer the copy
dialog with the `QTimer::singleShot` accept helper; answer the confirm with
`setPastePrompts`, recording the arguments. Wait with `QTest::qWaitFor` on the sidecar or the
status line.

1. Copy from a shot that is not open uses its saved settings: `copySettingsRequested(b)`, then
   Edit ▸ Paste onto a → panel exposure is b's; history +1.
2. Copy from the open shot includes its unsaved edits (change exposure on a, copy from a via the
   strip, paste onto b via the strip) → b's sidecar has the unsaved value.
3. Copy remembers the dialog's sections (`copySettings/sections` written) as Edit ▸ Copy does.
4. Paste onto a shot that is not open writes its sidecar at once and asks first: prompt called with
   `(1, "")`; b's sidecar has the exposure; b keeps rating 4 and Green; a's history unchanged;
   summary contains "Pasted settings onto".
5. Cancelling the question writes nothing (b's sidecar bytes unchanged; no status summary).
6. A selection with the open shot: prompt `(2, "a.dng")`; a has one more history step (Paste) and
   unsaved changes; b and c written; summary mentions "a.dng is open".
7. Only the open shot: no prompt (count stays 0), history +1, as Edit ▸ Paste.
8. A shot that cannot be written is counted and the rest go on: c's sidecar with
   `arraw:version="99"` → summary contains "could not be changed", tooltip names `c.dng`; b written.
9. Paste is offered in the strip only with settings held: `strip.pasteEnabled()` false at first,
   true after a copy.
10. Open shot in the crop mode is refused before asking: prompt not called; status names the file.

Additions to `tests/test_MainWindowLens.cpp` (use `LensWindow`):

11. "A paste from the strip records each target's own lens" (lensfun): copy from a with distortion
    on and a chosen lens recorded; paste onto b from the strip with the prompt answering yes →
    b's sidecar records `Matched` with the fixture's stamp.
12. "A paste from the strip waits for the lens database": `LensWindow(true)`, copy with distortion
    on, paste onto b → status contains "still loading", prompt never called, b's sidecar untouched.

Add `test_MainWindowPasteShots.cpp` to `arraw-widget-tests`.

### 6. Docs

`docs/todo.md`: replace the entry's first paragraph so it no longer promises a history step per
shot, and add a "Done" paragraph after it, before the export one:

> - **Film strip context menu, more operations** (user, 2026-10-20). Now: Rate, Label, Copy
>   Settings… / Paste Settings, Show in File Manager, Export…, Refresh Folder. Wanted: **Delete**
>   (to the trash, never a hard delete; confirm; raw and its sidecar together) and **Delete
>   Sidecar** (reset a shot's edits; confirm; only where a sidecar exists). Ideas, not decided:
>   *(the existing sub-bullets, unchanged)*
>   Items act on the selection if the clicked shot is in it, else on that shot alone; a shot
>   with unsaved edits open needs a rule for each item (export uses the saved state, paste the
>   session).
>
> Done (user, 2026-12-08, ADR 059): **Copy Settings… / Paste Settings in the film strip.** Copy
> acts on the clicked shot: the open photograph's current settings, else its sidecar's, through the
> same dialog and remembered sections as Edit ▸ Copy Settings…, into the one clipboard. Paste acts
> on the selection when the clicked shot is in it, else on that shot. The open photograph takes the
> paste as one history step, unsaved until Save; every other shot is pasted by
> `arraw::pasteToSidecar` on the `PasteWriter` thread and saved at once, with no history step and
> no undo, so the paste is always confirmed when a shot other than the open one is a target.
> Shots that cannot be read or written are counted; one summary on the status line. Not yet:
> `pasteToSidecar` in Python and the CLI.

Set this plan's `Status:` line to "implemented, <date>".

### APP done when

Both suites pass with `ARRAW_BUILD_PREFIX=container-` (`QT_QPA_PLATFORM=offscreen`
`./build/container-debug/tests/arraw-tests` and `arraw-widget-tests`; known flakes per memory),
`just format-check` clean, and a manual check in the app: right-click → Copy Settings… on an unopened
shot, select three shots including the open one → Paste Settings → confirm → thumbnails of the two
others refresh, the open one shows a Paste step.

## Not in this work (follow-ups)

- `pasteToSidecar` in Python (`src/python/BindSession.cpp` or a new `BindPaste.cpp`, ADR 018) and a
  CLI command (`arraw paste --from SRC --sections … FILES…`).
- "Sync Settings" (copy from the open shot and paste onto the selection in one step), Apply Preset ▸:
  both can call the same window path with a different look.
- A progress indicator beyond the status line for very large batches; cancelling a batch.

## Open points (default chosen; tell me to change)

1. The confirm's default button is **Paste** (as Reset All's is Reset). Alternative: Cancel as the
   default, since this cannot be undone.
2. The confirm does not list the sections. Alternative: `setDetailedText` with the section labels.
3. Closing the window while a batch is in flight waits for it silently. Alternative: ask, as for
   exports.
