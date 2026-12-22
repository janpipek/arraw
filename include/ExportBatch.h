#pragma once

#include <DecodeOptions.h>
#include <Develop.h>
#include <Diagnostics.h>
#include <ExportNaming.h>
#include <ExportSettings.h>
#include <ImageBuffer.h>
#include <ImageExport.h>
#include <LensResolution.h>
#include <MarksFilter.h>
#include <Photo.h>
#include <Progress.h>
#include <RenderDevice.h>
#include <Renderer.h>
#include <Snapshots.h>

#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace arraw {

/// @brief Decoded pixels that several exports share, with how they were decoded.
struct SharedPixels {
    /// @brief The decoded image.
    std::shared_ptr<const ImageBuffer> image;

    /// @brief Options the image was decoded with.
    DecodeOptions options;
};

/// @brief A photograph to export.
struct ExportItem {
    /// @brief File the photograph is read from.
    std::filesystem::path input;

    /// @brief The photograph opened already, when the caller has it.
    ///
    /// The caller vouches for it: an unreadable sidecar is not checked again, so a caller that
    /// opened the document must fail the file itself when its sidecar could not be read.
    std::optional<OpenDocument> document;

    /// @brief The decoded pixels, when the caller has them.
    std::optional<SharedPixels> pixels;

    /// @brief File to write, or nothing to name it by the batch's ::arraw::ExportNaming.
    std::optional<std::filesystem::path> destination;

    /// @brief Other files of the same shot (a camera JPEG beside a RAW) that no export replaces.
    std::vector<std::filesystem::path> companions;

    /// @brief Capture facts written over the source's in this item's file (with the capture group).
    CaptureOverrides captureOverrides;
};

/// @brief What stands in the way of writing a destination.
enum class PreflightState {
    Ready,        ///< Nothing; the file can be written.
    Exists,       ///< A file is there already; a dangling link, or a path that cannot be
                  ///< checked, counts as existing.
    IsInput,      ///< The destination is an input or a companion of the batch.
    Duplicate,    ///< An earlier item of the batch has the same destination.
    MovesSidecar, ///< Nothing is there, but an image of the same stem is: the new file would
                  ///< change that image's sidecar name, and with it the settings it is read with.
};

/// @brief What preflight found for one item.
struct PreflightEntry {
    /// @brief Position of the item in the batch.
    std::size_t index = 0;

    /// @brief File the item would be written to.
    std::filesystem::path destination;

    /// @brief What stands in the way, which of the states first applies in the order
    ///        IsInput, Duplicate, Exists, MovesSidecar.
    PreflightState state = PreflightState::Ready;

    /// @brief The file in the way: the input or companion for IsInput, the earlier item's input
    ///        for Duplicate, the image whose sidecar would move for MovesSidecar; empty otherwise.
    std::filesystem::path conflict;
};

/// @brief Names the files of a batch and checks each against everything it could damage.
///
/// A destination is the item's own, or `<folder>/<stem>.<suffix>` by @p naming (numbered under
/// DuplicateNames::Number, which also keeps clear of every input and every item's own
/// destination, but not of companions). Each is then checked against every input and companion
/// of the batch, by ASCII letter case on a case-insensitive file system, against the earlier
/// destinations, and against the file system. Earlier destinations are compared normalised and
/// by ASCII letter case, on every OS, as numbering does: preflight cannot ask the file system
/// about a file that has not been written yet.
///
/// A destination also stands in the way, for every format, when it would change the sidecar name
/// (::arraw::sidecarPath) of an image in its folder: a file of the same stem (ASCII letter case
/// ignored) and another name changes the sidecar of an image that is not a RAW, and of a RAW when
/// the new file is a RAW (a DNG) too. That image then loses its settings, and a new RAW adopts the
/// image's `<stem>.xmp`. A JPEG beside its RAW is not in the way, but any other same-stem image
/// is, whether or not it has a sidecar. Under DuplicateNames::Number the name of an item without
/// a destination is numbered past such stems; the numbering does not apply to an item with an
/// explicit destination, which keeps its name, gets the state MovesSidecar, and fails in the
/// batch (a caller that asks for one name checks it with ::arraw::sidecarMovedBy). The rule is
/// wider than `sidecarPath` on purpose: it is simple and never loses edits, and it ignores that
/// the image may already be named `<name>.<ext>.xmp`. Writes nothing.
/// @param items Photographs to export.
/// @param naming How to name the items that have no destination.
/// @return One entry per item, in order.
[[nodiscard]] std::vector<PreflightEntry> preflightExports(std::span<const ExportItem> items,
                                                           const ExportNaming& naming);

/// @brief A change made to a photograph after it is opened and before it is rendered, such as a
/// command line's flags.
///
/// Called after the snapshot is applied and before the lens is resolved, so the lens settings it
/// sets are the ones resolved. What it reports goes to the log it is given, and from there live to
/// the export's log and into ::arraw::ExportFileResult::warnings.
using ExportEdit = std::function<Photo(Photo, DiagnosticLog&)>;

/// @brief What one export does with every photograph of a batch.
struct ExportSpec {
    /// @brief What to render: the size and filter.
    RenderRequest request;

    /// @brief How to write the file.
    ExportOptions options;

    /// @brief The metadata groups to carry from the photograph; nothing is carried when absent.
    std::optional<MetadataSelection> metadata = MetadataSelection{};

    /// @brief Whether a photograph's sidecar is read (and its descriptive metadata carried); false
    /// opens each photograph bare.
    bool useSidecars = true;

    /// @brief Snapshot each photograph is developed as, before ::arraw::ExportSpec::edit; needs
    /// the sidecar.
    std::optional<SnapshotId> snapshot;

    /// @brief Which marks a photograph needs to be exported; used by the batch, not by one export.
    MarksFilter filter;

    /// @brief Change applied to each photograph before it is rendered; none when empty.
    ExportEdit edit;

    /// @brief How to name the files of items that have no destination.
    ExportNaming naming;

    /// @brief What to do with a destination that exists; applied by the batch.
    CollisionPolicy collisions = CollisionPolicy::Refuse;

    /// @brief Gives the lens database; empty for the process's own, loaded when a photograph
    /// asks for a correction.
    LensDatabaseProvider lensDatabase;
};

/// @brief Makes the spec of an export dialog's choices, with the defaults for everything else.
/// @param settings What the user chose.
/// @return The render request, the options and the metadata selection of @p settings, and a
/// naming of its format.
[[nodiscard]] ExportSpec exportSpecOf(const ExportSettings& settings);

/// @brief How one file's export ended.
enum class ExportStatus {
    Written,     ///< The file was written.
    Skipped,     ///< The destination was left as it was (by the batch).
    FilteredOut, ///< The photograph's marks did not pass the filter (by the batch).
    Failed,      ///< The file was not written; see ::arraw::ExportFileResult::problem and error.
    Cancelled,   ///< Cancelled before the file was written; nothing was written.
};

/// @brief Why a file failed, or was not written.
enum class ExportProblem {
    None,                      ///< Nothing.
    DestinationExists,         ///< A file is there and the policy refuses to replace it.
    DestinationIsInput,        ///< The destination is an input or a companion of the batch.
    DestinationWrittenEarlier, ///< An earlier file of the batch was written there.
    SidecarUnreadable,         ///< The photograph's sidecar could not be read.
    SnapshotMissing,           ///< The snapshot asked for is not in the sidecar.
    MetadataUnwritable,        ///< The metadata could not be written into the file.
    NeedsRaw,                  ///< A linear export of a photograph that is not a RAW.
    DestinationMovesSidecar,   ///< The destination would change the sidecar name of an image of
                               ///< the same stem, which would lose its settings.
    Other,                     ///< Anything else; see ::arraw::ExportFileResult::error.
};

/// @brief What became of one photograph's export.
struct ExportFileResult {
    /// @brief Position of the item in the caller's items (of its first occurrence, when the
    /// input is repeated); 0 from ::arraw::exportPhoto.
    std::size_t index = 0;

    /// @brief File the photograph was read from.
    std::filesystem::path input;

    /// @brief File written, or that would have been.
    std::filesystem::path destination;

    /// @brief How it ended.
    ExportStatus status = ExportStatus::Failed;

    /// @brief Why it failed, or was skipped.
    ExportProblem problem = ExportProblem::None;

    /// @brief The file in the way for a destination problem.
    std::filesystem::path conflict;

    /// @brief For ::arraw::ExportProblem::SnapshotMissing, how many snapshot entries the sidecar
    /// holds that this arraw cannot read.
    std::size_t unreadableSnapshots = 0;

    /// @brief What went wrong, as the library words it; empty unless failed.
    std::string error;

    /// @brief What a photographer should know of the file: what opening, editing, decoding and
    /// writing reported, up to where a failed file stopped. Never a device problem.
    std::vector<std::string> warnings;

    /// @brief What the lens corrections left out; notices of Info severity are not here.
    std::vector<std::string> lensNotices;

    /// @brief Whether the device rendered the file.
    bool onGpu = false;

    /// @brief Why the device did not render it, if it did not.
    DeviceProblem deviceProblem;
};

/// @brief Exports one photograph, in the order the command line does.
///
/// Opens the photograph (the item's document, else the file with its sidecar, else the file's own
/// metadata when `spec.useSidecars` is off), develops it as `spec.snapshot` says, applies
/// `spec.edit`, resolves the lens, decodes (the item's pixels when they were decoded with the
/// options the photograph asks for), renders through @p renderer, and writes the file with the
/// metadata. The destination is the item's, else in `spec.naming.folder` when it names one, else
/// beside the photograph. It checks no collision:
/// that is the batch's job, as is numbering names, so `spec.naming.duplicates` is not applied here.
///
/// Diagnostics reach @p log live, in order, except the decode's, which are collected but not
/// logged; an entry the decode repeats from when the photograph was opened is not repeated. Every
/// one is also collected in the result (the lens notices as
/// ::arraw::ExportFileResult::lensNotices, the others as warnings, in the order they happened).
/// Device problems are never warnings: the result says whether the device rendered the file and
/// what the problem was.
/// @param item Photograph to export.
/// @param spec What to do with it.
/// @param renderer Renders it; it belongs to the calling thread.
/// @param log Where the diagnostics go as they happen.
/// @param progress Channel for progress and cancellation, or null for none.
/// @return How it ended. Nothing is thrown: a failure is the result's status, and a cancellation
/// is ::arraw::ExportStatus::Cancelled with no file written.
[[nodiscard]] ExportFileResult exportPhoto(const ExportItem& item, const ExportSpec& spec,
                                           Renderer& renderer,
                                           DiagnosticLog& log = discardedDiagnostics(),
                                           ProgressChannel* progress = nullptr);

/// @brief What a batch tells its caller as it goes.
struct ExportBatchCallbacks {
    /// @brief Report of the progress of the file being exported, which may be empty.
    ///
    /// Called with the file's position among the batch's distinct photographs (not the position
    /// among the caller's items, which ::arraw::ExportFileResult::index gives), how many distinct
    /// photographs there are, and how far the file has got. Only files that are rendered report;
    /// one that is filtered out, skipped or refused does not. A file reports its decode from 0 to
    /// 1 and then its render from 0 to 1, so the fraction is not monotonic within a file. An
    /// exception thrown from it fails the file being exported.
    std::function<void(std::size_t index, std::size_t count, const Progress& progress)> onProgress;

    /// @brief Report of each file's result as the file ends, in order, which may be empty.
    ///
    /// Also called for every file left unexported by a cancellation. An exception thrown from it
    /// propagates out of the batch.
    std::function<void(const ExportFileResult& result)> onFile;
};

/// @brief What a batch came to.
struct ExportBatchResult {
    /// @brief One result per distinct photograph, in order; each result's
    /// ::arraw::ExportFileResult::index is the position of its item among the caller's items,
    /// which is the position in this list when no input is repeated.
    std::vector<ExportFileResult> files;

    /// @brief Count of files that were written.
    std::size_t written = 0;

    /// @brief Count of files left as they were.
    std::size_t skipped = 0;

    /// @brief Count of photographs whose marks did not pass the filter.
    std::size_t filteredOut = 0;

    /// @brief Count of files that failed.
    std::size_t failed = 0;

    /// @brief Count of files left unexported by a cancellation.
    std::size_t cancelled = 0;
};

/// @brief Exports a list of photographs, one after another.
///
/// A photograph given twice (by the file it names, links resolved) is exported once, the first
/// time. Every input and companion is protected: a destination that is one fails its file under
/// every policy. Each item in turn is first tested against `spec.filter` by the marks of its
/// document or sidecar (read alone, so a filtered-out photograph is never opened); named, as
/// ::arraw::preflightExports names it; checked against the inputs, the files this batch has
/// written so far and the file system; and then exported by ::arraw::exportPhoto to exactly the
/// path checked. A file that fails does not stop the others. A destination that an earlier file
/// failed to write is not "written earlier".
///
/// A destination that an earlier file of the batch wrote is never replaced, whatever
/// `spec.collisions` says: the file fails with ::arraw::ExportProblem::DestinationWrittenEarlier,
/// or is skipped with it under CollisionPolicy::Skip. The policy decides only about files that
/// were there before the batch. Files are compared as the command line does: links resolved, letter
/// case kept, and the file system asked where the path exists.
///
/// The batch is cancelled between files only: when @p progress is cancelled the file in progress
/// finishes, and every file after it is left as ::arraw::ExportStatus::Cancelled, with nothing
/// more written.
/// @param items Photographs to export.
/// @param spec What to do with each.
/// @param renderer Renders them; it belongs to the calling thread.
/// @param callbacks What to tell the caller as the batch goes.
/// @param log Where the diagnostics go as they happen.
/// @param progress Channel to cancel the batch by, or null for none; its own callback is not
/// called, as ::arraw::ExportBatchCallbacks::onProgress carries the progress.
/// @return The results and counts. Exceptions thrown by @p callbacks.onFile propagate.
[[nodiscard]] ExportBatchResult runExportBatch(std::span<const ExportItem> items,
                                               const ExportSpec& spec, Renderer& renderer,
                                               const ExportBatchCallbacks& callbacks = {},
                                               DiagnosticLog& log = discardedDiagnostics(),
                                               ProgressChannel* progress = nullptr);

} // namespace arraw
