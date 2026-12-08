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
/// Opens the photograph with ::arraw::openDocument, carries the look with the overload of
/// ::arraw::withLook over a ::arraw::Photo, and saves as ::arraw::EditSession::save does: the
/// develop state, the negative and the saved base the sidecar had. No mark is written; snapshots,
/// foreign namespaces and everything else the file holds stay (::arraw::writeSidecar).
///
/// Everything outside the chosen sections stays, local adjustments and spots included (no copy
/// section carries them), and the rules of ::arraw::withLook apply: skipped sections, grain
/// seeds, the geometry rules.
///
/// The lens the corrections are found for is the photograph's own: when the paste turns a
/// correction on and none is recorded, it is matched in @p lensDatabase and recorded
/// (::arraw::recordLensMatch, ADR 050 section 6). Without a database such a paste is refused with
/// ::arraw::SidecarPasteStatus::LensDatabaseNeeded.
///
/// Nothing is written when the state and negative come out as they were, so a photograph with no
/// sidecar keeps having none. There is no history: the change is saved and cannot be undone
/// (ADR 059).
///
/// Blocking: reads the file's description and its sidecar and waits for the sidecar's lock, so a
/// GUI calls it off its interface thread. A write another process makes between the read and the
/// write is overwritten in the fields arraw owns, as a session's Save would overwrite it.
/// @param photo Path of the photograph.
/// @param look Settings to paste, and whether they came from a RAW.
/// @param sections Sections of @p look to paste, in any order.
/// @param lensDatabase Database to record the lens match in; null for none. Not owned.
/// @param log Where reading the photograph reports what a photographer should know.
/// @param entropy Where a new grain seed's bits come from; empty for `std::random_device`.
/// @return What was done, and the sections left out.
/// @throws std::runtime_error if the photograph cannot be opened (::arraw::openDocument) or its
/// sidecar cannot be written (::arraw::writeSidecar: not XMP, of a newer version, not writable).
/// @throws ::arraw::SidecarLockTimeout if another writer holds the lock too long.
/// @throws std::invalid_argument as ::arraw::withLook (a section that cannot be copied, a value
/// of @p look that is not valid). In every case nothing was written.
[[nodiscard]] SidecarPaste pasteToSidecar(const std::filesystem::path& photo, const Look& look,
                                          std::span<const CopySection> sections,
                                          const LensDatabase* lensDatabase,
                                          DiagnosticLog& log = discardedDiagnostics(),
                                          const GrainEntropy& entropy = {});

} // namespace arraw
