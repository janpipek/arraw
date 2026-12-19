#include "SidecarPaste.h"

#include <EditSession.h>
#include <LensDatabase.h>
#include <Snapshots.h>

#include <utility>

using namespace arraw;

SidecarPaste arraw::pasteToSidecar(const std::filesystem::path& photo,
                                   const CopiedSettings& copiedSettings,
                                   std::span<const CopySection> sections,
                                   const LensDatabase* lensDatabase, DiagnosticLog& log,
                                   const GrainEntropy& entropy) {
    OpenDocument document = openDocument(photo, log);
    const AppliedCopiedSettings applied =
        withCopiedSettings(document.photo, copiedSettings, sections, entropy);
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
