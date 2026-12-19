#include <ExportBatch.h>
#include <ImageImport.h>

#include <algorithm>
#include <exception>
#include <stdexcept>
#include <string_view>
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

        const RenderOutcome developed =
            renderer.develop(*source, photo.state(), lens, spec.request, progress, item.input);
        result.onGpu = developed.onGpu;
        result.deviceProblem = developed.problem;

        if (progress != nullptr && progress->cancelled()) {
            throw Cancelled();
        }
        std::optional<ExportMetadata> metadata;
        if (spec.metadata) {
            metadata = ExportMetadata{item.input, photo.marks(), *spec.metadata, spec.useSidecars};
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

} // namespace arraw
