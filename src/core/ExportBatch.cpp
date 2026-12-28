#include "PathKeys.h"

#include <CropGeometry.h>
#include <ExportBatch.h>
#include <ImageImport.h>

#include <algorithm>
#include <exception>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

namespace arraw {

namespace {

/// @brief Log that passes every diagnostic on, keeps a copy, and notes an unreadable sidecar.
class TeeLog final : public DiagnosticLog {
public:
    /// @brief Wraps the log diagnostics go on to.
    /// @param next Log that receives every diagnostic live; must outlive this one.
    explicit TeeLog(DiagnosticLog& next) : next_(next) {}

    void record(const Diagnostic& diagnostic) override {
        sidecarUnreadable = sidecarUnreadable || diagnostic.notice == Notice::SidecarUnreadable;
        kept.record(diagnostic);
        next_.record(diagnostic);
    }

    /// @brief Whether a sidecar was reported unreadable.
    bool sidecarUnreadable = false;

    /// @brief What was recorded.
    CollectedDiagnostics kept;

private:
    DiagnosticLog& next_;
};

/// @brief Describes diagnostics as sentences.
/// @param log What was collected.
/// @param skipInfo Whether to leave out the entries of Info severity.
/// @return One sentence per entry kept, in order.
std::vector<std::string> describeAll(const CollectedDiagnostics& log, bool skipInfo = false) {
    std::vector<std::string> sentences;
    for (const Diagnostic& entry : log.entries()) {
        if (!skipInfo || entry.severity != Severity::Info) {
            sentences.push_back(describe(entry));
        }
    }
    return sentences;
}

/// @brief Whether a collection holds a diagnostic of the same notice, subject and severity.
bool holdsSame(const CollectedDiagnostics& log, const Diagnostic& diagnostic) {
    return std::ranges::any_of(log.entries(), [&](const Diagnostic& entry) {
        return entry.notice == diagnostic.notice && entry.severity == diagnostic.severity &&
               entry.subject == diagnostic.subject;
    });
}

/// @brief Whether a failure is the metadata's, as ::arraw::exportImage words it.
bool isMetadataFailure(const std::exception& problem) {
    return std::string_view(problem.what()).find("Cannot write the metadata") !=
           std::string_view::npos;
}

/// @brief A failure that has a problem of its own.
class Stop final : public std::runtime_error {
public:
    /// @brief Makes the failure.
    /// @param problem Why the file failed.
    /// @param error What went wrong, in the library's words.
    /// @param unreadableSnapshots Snapshot entries the sidecar holds that cannot be read.
    Stop(ExportProblem problem, const std::string& error, std::size_t unreadableSnapshots = 0)
        : std::runtime_error(error), problem(problem), unreadableSnapshots(unreadableSnapshots) {}

    /// @brief Why the file failed.
    ExportProblem problem;

    /// @brief Snapshot entries the sidecar holds that cannot be read.
    std::size_t unreadableSnapshots;
};

/// @brief Tests a photograph's marks against the filter, never throwing.
/// @param item Photograph to test.
/// @param spec Gives the filter.
/// @return Nothing when the photograph is wanted; else a result with the status set: filtered
/// out, or failed when its marks cannot be read.
std::optional<ExportFileResult> unwanted(const ExportItem& item, const ExportSpec& spec) {
    ExportFileResult result{.input = item.input};
    try {
        const bool passes = item.document
                                ? spec.filter.matches(item.document->photo.marks())
                                : passesMarksFilter(spec.filter, item.input, spec.useSidecars);
        if (passes) {
            return std::nullopt;
        }
        result.status = ExportStatus::FilteredOut;
    } catch (const std::exception& problem) {
        result.status = ExportStatus::Failed;
        result.problem = ExportProblem::SidecarUnreadable;
        result.error = problem.what();
    }
    return result;
}

/// @brief Tells whether the file system holds something at a path; a link, dangling or not, and
///        a path that cannot be checked count as holding it.
bool occupied(const std::filesystem::path& path) {
    std::error_code error;
    return std::filesystem::symlink_status(path, error).type() !=
           std::filesystem::file_type::not_found;
}

} // namespace

ExportSpec exportSpecOf(const ExportSettings& settings) {
    ExportSpec spec;
    spec.request = requestOf(settings);
    spec.options = optionsOf(settings);
    spec.metadata = selectionOf(settings);
    spec.naming.format = settings.format;
    return spec;
}

ExportFileResult exportPhoto(const ExportItem& item, const ExportSpec& spec, Renderer& renderer,
                             DiagnosticLog& log, ProgressChannel* progress) {
    ExportFileResult result{.input = item.input};
    TeeLog general(log);
    try {
        if (item.destination) {
            result.destination = *item.destination;
        } else if (!spec.naming.folder.empty()) {
            result.destination =
                spec.naming.folder / suggestedPath(item.input.filename(), spec.naming.format);
        } else {
            result.destination = suggestedPath(item.input, spec.naming.format);
        }

        // The document first: what the file declares is said when the photograph opens rather
        // than when its pixels arrive.
        std::optional<OpenDocument> document = item.document;
        std::optional<Photo> loaded;
        if (!document && spec.useSidecars) {
            document = openDocument(item.input, general);
        }
        if (document) {
            if (spec.snapshot && !general.sidecarUnreadable) {
                const Snapshot* snapshot = document->snapshots.find(*spec.snapshot);
                if (snapshot == nullptr) {
                    throw Stop(ExportProblem::SnapshotMissing,
                               "there is no snapshot " + std::to_string(spec.snapshot->value) +
                                   " in its sidecar",
                               document->unreadableSnapshots);
                }
                document->photo = withSnapshot(document->photo, *snapshot);
            }
            loaded = std::move(document->photo);
        } else {
            if (spec.snapshot) {
                throw Stop(ExportProblem::SnapshotMissing,
                           "snapshots live in the sidecar, which is not read");
            }
            loaded = Photo(item.input, readImageMetadata(item.input, general));
        }
        // Opened bare, the photograph would export without the edits its photographer made.
        if (general.sidecarUnreadable) {
            throw Stop(ExportProblem::SidecarUnreadable,
                       "its sidecar could not be read, so its edits are not applied");
        }

        Photo photo = std::move(*loaded);
        if (spec.edit) {
            photo = spec.edit(std::move(photo), general);
        }

        // The corrections the photograph asks for: the database is loaded only then.
        LensCorrection lens;
        if (photo.negative().lens.any()) {
            TeeLog lensLog(log);
            lens = spec.lensDatabase ? lensCorrectionFor(photo, spec.lensDatabase(), lensLog)
                                     : lensCorrectionFor(photo, lensLog);
            result.lensNotices = describeAll(lensLog.kept, true);
        }

        // Decoded before the device is involved: a file that cannot be read is the input's
        // failure, whichever device would have developed it. The decode's diagnostics are
        // collected, not logged, and one said when the photograph opened is not said again.
        const DecodeOptions wanted = decodeOptionsFor(photo, false);
        std::shared_ptr<const ImageBuffer> source;
        if (item.pixels && item.pixels->image && item.pixels->options == wanted) {
            source = item.pixels->image;
        } else {
            CollectedDiagnostics decoded;
            source = std::make_shared<const ImageBuffer>(
                loadImage(item.input, decoded, wanted, progress));
            for (const Diagnostic& entry : decoded.entries()) {
                if (!holdsSame(general.kept, entry)) {
                    general.kept.record(entry);
                }
            }
        }

        // A JPEG, PNG or TIFF has no camera space to be linear in.
        if (spec.request.rendering == Rendering::LinearCamera &&
            !std::holds_alternative<CameraNative>(source->encoding())) {
            throw Stop(ExportProblem::NeedsRaw, "a linear export needs a RAW");
        }

        // Said once per photograph, here rather than where the plan is made, which runs for
        // every render: a stored crop off its locked aspect is narrowed (ADR 014).
        if (const auto snap = cropSnapFor(shapeOf(*source), photo.state().settings.geometry)) {
            general.record({.notice = Notice::CropSnapped,
                            .severity = Severity::Warning,
                            .subject = item.input,
                            .values = {snap->stored, snap->locked}});
        }

        const RenderOutcome developed =
            renderer.develop(*source, photo.state(), lens, spec.request, progress, item.input);
        result.onGpu = developed.onGpu;
        result.deviceProblem = developed.problem;

        if (progress != nullptr && progress->cancelled()) {
            throw Cancelled();
        }
        std::optional<ExportMetadata> metadata;
        if (spec.metadata) {
            metadata = ExportMetadata{item.input, photo.marks(), *spec.metadata, spec.useSidecars,
                                      item.captureOverrides};
        }
        try {
            exportImage(developed.image, result.destination, spec.options, metadata, general);
        } catch (const std::runtime_error& problem) {
            if (isMetadataFailure(problem)) {
                throw Stop(ExportProblem::MetadataUnwritable, problem.what());
            }
            throw;
        }
        result.status = ExportStatus::Written;
    } catch (const Cancelled&) {
        result.status = ExportStatus::Cancelled;
        result.problem = ExportProblem::None;
    } catch (const Stop& stop) {
        result.status = ExportStatus::Failed;
        result.problem = stop.problem;
        result.error = stop.what();
        result.unreadableSnapshots = stop.unreadableSnapshots;
    } catch (const std::exception& problem) {
        result.status = ExportStatus::Failed;
        result.problem = ExportProblem::Other;
        result.error = problem.what();
    } catch (...) {
        result.status = ExportStatus::Failed;
        result.problem = ExportProblem::Other;
        result.error = "Unknown error while exporting";
    }
    result.warnings = describeAll(general.kept);
    return result;
}

ExportBatchResult runExportBatch(std::span<const ExportItem> items, const ExportSpec& spec,
                                 Renderer& renderer, const ExportBatchCallbacks& callbacks,
                                 DiagnosticLog& log, ProgressChannel* progress) {
    // Each photograph once, the first time, remembering where the caller had it.
    std::vector<ExportItem> distinct;
    std::vector<std::size_t> positions;
    {
        FilesByKey seen;
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (seen.emplace(pathKey(items[i].input), items[i].input).second) {
                distinct.push_back(items[i]);
                positions.push_back(i);
            }
        }
    }

    ExportBatchResult batch;
    batch.files.reserve(distinct.size());

    // Names, and the inputs and companions no destination may be; the rest of what preflight says
    // is decided at each item's turn.
    std::vector<PreflightEntry> named;
    try {
        named = preflightExports(distinct, spec.naming);
    } catch (const std::exception& problem) {
        for (std::size_t i = 0; i < distinct.size(); ++i) {
            batch.files.push_back({.index = positions[i],
                                   .input = distinct[i].input,
                                   .status = ExportStatus::Failed,
                                   .problem = ExportProblem::Other,
                                   .error = problem.what()});
            ++batch.failed;
            if (callbacks.onFile) {
                callbacks.onFile(batch.files.back());
            }
        }
        return batch;
    }
    // The file exported is the file checked: the item carries the name the batch settled on.
    for (std::size_t i = 0; i < distinct.size(); ++i) {
        distinct[i].destination = named[i].destination;
    }

    FilesByKey written;
    bool stopped = false;
    for (std::size_t i = 0; i < distinct.size(); ++i) {
        const ExportItem& item = distinct[i];
        const PreflightEntry& entry = named[i];
        ExportFileResult result{
            .index = positions[i], .input = item.input, .destination = entry.destination};
        stopped = stopped || (progress != nullptr && progress->cancelled());

        std::optional<ExportFileResult> rejected;
        if (stopped) {
            result.status = ExportStatus::Cancelled;
        } else if (spec.filter.isActive() && (rejected = unwanted(item, spec))) {
            result.status = rejected->status;
            result.problem = rejected->problem;
            result.error = std::move(rejected->error);
        } else if (entry.state == PreflightState::IsInput) {
            // A failure here; the app leaves such items out beforehand, from its preflight, and
            // reports them as skipped (open question 1).
            result.status = ExportStatus::Failed;
            result.problem = ExportProblem::DestinationIsInput;
            result.conflict = entry.conflict;
            result.error = entry.destination.string() + " is an input of the batch";
        } else if (const auto earlier = sameFileIn(entry.destination, written)) {
            // Never replaced, whatever the policy: the earlier file is this batch's own work.
            result.problem = ExportProblem::DestinationWrittenEarlier;
            result.conflict = *earlier;
            if (spec.collisions == CollisionPolicy::Skip) {
                result.status = ExportStatus::Skipped;
            } else {
                result.status = ExportStatus::Failed;
                result.error =
                    entry.destination.string() + " was written by an earlier file of the batch";
            }
        } else if (occupied(entry.destination) && spec.collisions != CollisionPolicy::Overwrite) {
            result.problem = ExportProblem::DestinationExists;
            result.conflict = entry.destination;
            if (spec.collisions == CollisionPolicy::Skip) {
                result.status = ExportStatus::Skipped;
            } else {
                result.status = ExportStatus::Failed;
                result.error = entry.destination.string() + " exists already";
            }
        } else if (entry.state == PreflightState::MovesSidecar) {
            // Not a collision to overwrite or skip: the other image would lose its settings.
            result.status = ExportStatus::Failed;
            result.problem = ExportProblem::DestinationMovesSidecar;
            result.conflict = entry.conflict;
            result.error = entry.destination.string() + " would change the sidecar name of " +
                           entry.conflict.string();
        } else {
            // The file's own channel only reports; the batch is cancelled between files.
            ProgressChannel channel([&](const Progress& report) {
                if (callbacks.onProgress) {
                    callbacks.onProgress(i, distinct.size(), report);
                }
            });
            result = exportPhoto(item, spec, renderer, log, &channel);
            result.index = positions[i];
            if (result.status == ExportStatus::Written) {
                written.emplace(pathKey(result.destination), item.input);
            }
        }

        stopped = stopped || result.status == ExportStatus::Cancelled;
        switch (result.status) {
        case ExportStatus::Written:
            ++batch.written;
            break;
        case ExportStatus::Skipped:
            ++batch.skipped;
            break;
        case ExportStatus::FilteredOut:
            ++batch.filteredOut;
            break;
        case ExportStatus::Failed:
            ++batch.failed;
            break;
        case ExportStatus::Cancelled:
            ++batch.cancelled;
            break;
        }
        batch.files.push_back(std::move(result));
        if (callbacks.onFile) {
            callbacks.onFile(batch.files.back());
        }
    }
    return batch;
}

} // namespace arraw
