#pragma once

#include <Diagnostics.h>
#include <ExifInfo.h>
#include <ExportBatch.h>
#include <ExternalTools.h>
#include <Photo.h>
#include <Progress.h>
#include <RenderDevice.h>
#include <Snapshots.h>
#include <WhiteBalance.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace arraw {

/// @brief Field of the capture exposure a frame's brightness is computed from.
enum class CaptureField {
    ExposureTime, ///< Shutter time (ExposureTime).
    FNumber,      ///< Aperture (FNumber).
    Iso,          ///< Sensitivity (ISOSpeedRatings, PhotographicSensitivity).
};

/// @brief Gives the words a message names a capture field by.
/// @param field Field to name.
/// @return "the shutter time", "the f-number" or "the ISO".
[[nodiscard]] std::string_view nameOf(CaptureField field);

/// @brief Exposure a frame was captured with, as its EXIF records it.
struct CaptureExposure {
    /// @brief Shutter time in seconds; absent when not recorded or not positive.
    std::optional<URational> exposureTime;

    /// @brief Aperture as an f-number; absent when not recorded or not positive.
    std::optional<URational> fNumber;

    /// @brief Sensitivity as an ISO speed; absent when not recorded or zero.
    std::optional<std::uint32_t> iso;

    /// @brief Fields that are absent, in enumeration order.
    std::vector<CaptureField> missing;

    /// @brief Brightness in stops, `log2(t × ISO / N²)`; absent when a field is missing.
    std::optional<double> brightness;

    friend bool operator==(const CaptureExposure&, const CaptureExposure&) = default;
};

/// @brief Reads the capture exposure of a frame.
/// @param exif What the frame's file records.
/// @return The three fields, those missing, and the brightness when none is.
[[nodiscard]] CaptureExposure captureExposureOf(const ExifInfo& exif);

/// @brief Why a frame cannot be handed to a tool in the mode asked for.
enum class FrameProblemReason {
    SidecarUnreadable, ///< Its sidecar could not be read, so its edits would be lost.
    NotRaw,            ///< Linear: it is not a RAW, so it has no camera space.
    DifferentCamera,   ///< Linear: its camera colour differs from the reference's.
    MissingCapture,    ///< Linear: it lacks a capture field that other frames record.
    ExposureSpread,    ///< Linear: it is too far in brightness from the darkest frame.
    SizeMismatch,      ///< Linear focus stack: its size after orientation is not the reference's.
};

/// @brief What stands in the way of one frame.
struct FrameProblem {
    /// @brief Position of the frame in the run.
    std::size_t frame = 0;

    /// @brief Why the frame cannot go.
    FrameProblemReason reason = FrameProblemReason::SidecarUnreadable;

    /// @brief A sentence for the user that names the frame by its file name.
    std::string detail;
};

/// @brief A frame opened as the mode of a run reads it.
struct ToolFrameInput {
    /// @brief The photograph: bare, or with its own or the open shot's settings.
    Photo photo;

    /// @brief What its file records about the capture; read in linear mode only, else empty.
    ExifInfo exif{};

    /// @brief Whether its sidecar was read and could not be.
    bool sidecarUnreadable = false;
};

/// @brief Opens a frame as a mode reads it.
///
/// - Original and ignore settings: the file alone, no sidecar read, @p document ignored, so a RAW
///   has ::arraw::defaultStateFor and the default negative, and a JPEG, PNG or TIFF the identity.
/// - Apply settings and linear: @p document when given (the open shot, with its unsaved edits);
///   else the file with its sidecar, as its active state (no snapshot is switched to).
///
/// Linear also reads the EXIF. Diagnostics go to @p log; an unreadable sidecar is
/// flagged rather than thrown.
/// @param mode Mode of the run.
/// @param path File of the frame.
/// @param document The open shot's document when this frame is the open shot, else nothing.
/// @param log Where to report what a photographer should know about the file.
/// @return The frame.
/// @throws std::runtime_error if the file cannot be opened or is not an image.
[[nodiscard]] ToolFrameInput openFrame(FrameMode mode, const std::filesystem::path& path,
                                       const std::optional<OpenDocument>& document,
                                       DiagnosticLog& log = discardedDiagnostics());

/// @brief How the frames of a run are handed over: what preflight found and, in linear mode,
/// how each frame is matched.
struct FramePlan {
    /// @brief Mode of the run.
    FrameMode mode = FrameMode::ApplySettings;

    /// @brief Files of the frames, in order; ::arraw::toolFrame looks a frame up by its path.
    std::vector<std::filesystem::path> frames{};

    /// @brief Position of the reference frame.
    std::size_t reference = 0;

    /// @brief Linear: Exposure of each frame in EV, `B_min − B_i` (0 or less); else empty.
    std::vector<double> frameExposure{};

    /// @brief Linear: stops the reference is above the darkest frame, `B_ref − B_min`.
    double headroom = 0.0;

    /// @brief Linear: light every frame is balanced for (a Custom white balance), the reference's.
    ColourTemperature whiteBalance{};

    /// @brief Linear: the darkest frame's capture exposure, which every frame then has.
    CaptureExposure commonExposure{};

    /// @brief Linear: Exposure of the result, the reference's plus the headroom, within the
    /// Exposure range.
    float resultExposure = 0.0F;

    /// @brief Capture fields no frame records, left out of every frame's brightness.
    std::vector<CaptureField> leftOut{};

    /// @brief What the user should know but does not stop the run.
    std::vector<std::string> warnings{};

    /// @brief What stops the run; empty when the frames can go.
    std::vector<FrameProblem> problems{};

    /// @brief Tells whether nothing stands in the way.
    [[nodiscard]] bool ready() const noexcept {
        return problems.empty();
    }
};

/// @brief Checks the frames of a run and, in linear mode, matches them.
///
/// Apply settings and linear fail a frame whose sidecar could not be read. Linear also
/// fails, each problem naming the frame: a frame that is not a RAW; a camera colour (`toWorking`,
/// `daylightScale`) unlike the reference's beyond 1e-4; a capture field some frames record and
/// this one does not; a brightness more than 5 EV above the darkest frame's; and, for a focus
/// stack, a size after orientation unlike the reference's. A field no frame records is left out
/// of every brightness, with a warning.
///
/// A panorama in apply settings or linear warns, naming them, of RAW frames without lens
/// corrections: it may show seams. The warning never stops the run; other kinds and modes give
/// none.
///
/// Linear matching: frame `i` gets Exposure `B_min − B_i`; the headroom is `B_ref − B_min`; the
/// result's Exposure is the reference's plus the headroom, clamped to the Exposure range with a
/// warning; the white balance is the reference's light (As Shot resolved to the light its
/// decode applied, a Custom half left unnamed likewise, as rendering resolves them).
/// @param mode Mode of the run.
/// @param kind Kind of the tool.
/// @param frames Frames, as ::arraw::openFrame opened them.
/// @param reference Position of the reference frame.
/// @return The plan; its problems say whether the run may go on.
/// @throws std::invalid_argument if there are no frames or @p reference is not one of them.
[[nodiscard]] FramePlan planFrames(FrameMode mode, ExternalToolKind kind,
                                   std::span<const ToolFrameInput> frames, std::size_t reference);

/// @brief Gives the photograph a frame is rendered as.
///
/// Linear: the frame reset (::arraw::resetState: no tone, colour, look, crop, rotation, spots or
/// masks), with its own noise reduction, lens corrections and demosaic, the plan's white balance
/// as Custom, and its Exposure from the plan. Every other mode: the frame as it is.
/// @param frame Frame as opened, by its path one of the plan's.
/// @param plan Plan of the run, without problems.
/// @return The photograph to render.
/// @throws std::invalid_argument in linear mode if the plan has problems or does not hold the
/// frame.
[[nodiscard]] Photo toolFrame(const Photo& frame, const FramePlan& plan);

/// @brief Gives what the export batch does with every frame of a mode.
///
/// A TIFF carrying the capture group of metadata only, no snapshot, every frame whatever its
/// marks, existing files refused. Ignore settings reads no sidecar; apply settings and linear do.
/// Ignore and apply settings are 16-bit Adobe RGB; linear is a camera-space rendering at the
/// tool's linear depth (16 bits, or 32 for float). The edit is left empty: a linear run sets it
/// to ::arraw::toolFrame with its plan.
/// @param mode Mode of the run.
/// @param tool Tool being run.
/// @return The spec.
/// @throws std::invalid_argument for original, which renders nothing.
[[nodiscard]] ExportSpec frameSpecOf(FrameMode mode, const ExternalTool& tool);

/// @brief What a run of an external tool is asked to do.
struct ExternalToolJob {
    /// @brief Tool to run; it must be valid by ::arraw::validateTool.
    ExternalTool tool;

    /// @brief Mode of the run; the tool's default when absent. It must be one the tool accepts.
    std::optional<FrameMode> mode;

    /// @brief Files of the frames, in order; no file may appear twice.
    std::vector<std::filesystem::path> frames;

    /// @brief The open shot, when it is one of the frames and its unsaved edits are to go along.
    ///
    /// Matched to a frame by its file, and used in apply settings and linear only.
    std::optional<OpenDocument> document;

    /// @brief Position of the reference frame.
    std::size_t reference = 0;

    /// @brief Where the tool's programs were found, as ::arraw::findPrograms gives them; a
    /// program in it that was not found fails the run before anything is written. A program not
    /// listed is started by its name.
    std::vector<ProgramLocation> programs;

    /// @brief Folder to make the working folder in; the system's temporary folder when empty.
    std::filesystem::path workRoot;

    /// @brief Whether to keep the working folder after a success or a cancel; a failure keeps it
    /// whatever this says.
    bool keepWorkdir = false;

    /// @brief What the front end asked of the render device, for handing over frames.
    DevicePolicy devicePolicy;

    /// @brief Makes the render device; empty for the CPU alone.
    RenderDeviceFactory deviceFactory;

    /// @brief Gives the bytes free on the file system of a folder; empty for the system's answer.
    /// A seam for tests.
    std::function<std::uintmax_t(const std::filesystem::path&)> freeSpace;
};

/// @brief Part of a run.
enum class ToolPhase {
    HandingOver, ///< Rendering or copying the frames, one by one.
    Running,     ///< Running the tool's steps, one by one.
    Importing,   ///< Checking, placing and recording the result.
};

/// @brief How far a run has got.
struct ToolProgress {
    /// @brief Part being worked on.
    ToolPhase phase = ToolPhase::HandingOver;

    /// @brief Position of the frame or step being worked on; 0 when importing.
    std::size_t index = 0;

    /// @brief Number of frames or steps in the phase; 1 when importing.
    std::size_t count = 1;

    /// @brief What is being worked on: a frame's file name, or a step's program.
    std::string label;

    /// @brief Fraction of the phase done, from 0 to 1.
    double fraction = 0.0;
};

/// @brief What a run came to.
struct ExternalToolResult {
    /// @brief The result as placed beside the first source; empty unless the run succeeded.
    std::filesystem::path result;

    /// @brief The working folder when it remains (a failure after the free-space check, or a kept
    /// or undeletable folder).
    std::filesystem::path workdir;

    /// @brief The tool's log, while the working folder remains; else empty.
    std::filesystem::path log;

    /// @brief How each frame was handed over; empty in original mode and when preflight failed.
    std::vector<ExportFileResult> frames;

    /// @brief What stops the frames from going (preflight).
    std::vector<FrameProblem> problems;

    /// @brief Position of the step that failed.
    std::optional<std::size_t> failedStep;

    /// @brief A sentence for the user that says what failed; empty after a success or a cancel.
    std::string error;

    /// @brief Whether the run was cancelled; nothing is left but a kept working folder.
    bool cancelled = false;

    /// @brief What the user should know that did not stop the run.
    std::vector<std::string> warnings;

    /// @brief Whether the run ended with a placed result.
    [[nodiscard]] bool succeeded() const {
        return !result.empty();
    }
};

/// @brief Runs an external tool on frames and imports its result.
///
/// The frames are opened as the mode asks and checked (::arraw::planFrames); nothing is written
/// when that fails, a frame repeats or free space falls short (best effort: the frames' bytes
/// times 4 for a panorama, 3 for a focus stack, 2 for a custom tool in the working folder, the
/// expected result in the first source's folder). The frames are then copied (original) or rendered
/// (::arraw::frameSpecOf) into a fresh working folder as `frame-NNN.<ext>`, through a Renderer
/// that is destroyed before the first step. The steps run in the working folder, their output in
/// `tool.log`. `{output}` must exist at the end; it is placed beside the first source as
/// `<stem><suffix>.<extension>` under a free name (::arraw::placeResult) and gets a sidecar with
/// its provenance.
///
/// Linear frames are matched by the plan (::arraw::toolFrame) and carry the darkest frame's
/// exposure in their EXIF. The tool's `{output}` is read as linear camera values in the
/// reference's encoding and placed as a linear DNG, `<stem><suffix>.dng`, with the reference's
/// capture metadata, the darkest frame's exposure and BaselineExposure `E_ref + h`; transparent
/// pixels become black. Its sidecar holds the provenance and a starting state: its defaults with
/// the Exposure `E_ref + h` (within the range), the reference's base look and noise reduction off.
///
/// The working folder is deleted afterwards unless the job keeps it, the run failed after the
/// free-space check (every failure from then on keeps it, for the log and the frames), or it
/// cannot be deleted (then a warning names it).
/// @param job What to run.
/// @param onProgress Receives the progress, on the calling thread; may be empty.
/// @param log Where the diagnostics of the frames go.
/// @param cancel Channel to cancel the run by, from any thread, or null for none.
/// @return What came of it. Nothing is thrown for a failure or a cancel.
/// @throws std::invalid_argument if the tool is invalid or does not accept the mode, there are
/// fewer frames than its kind needs, the reference is not a frame, or a frame repeats.
[[nodiscard]] ExternalToolResult
runExternalTool(const ExternalToolJob& job,
                const std::function<void(const ToolProgress&)>& onProgress = {},
                DiagnosticLog& log = discardedDiagnostics(), ProgressChannel* cancel = nullptr);

} // namespace arraw
