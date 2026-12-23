#include "LinearTiff.h"
#include "PathKeys.h"
#include "ProcessingPlan.h"
#include "ResultPlacement.h"
#include "ToolProcess.h"

#include <Develop.h>
#include <DevelopState.h>
#include <Edits.h>
#include <ExportSettings.h>
#include <ExternalToolRun.h>
#include <ImageExport.h>
#include <ImageImport.h>
#include <Sidecar.h>
#include <ToneSettings.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <fstream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <utility>
#include <variant>

namespace arraw {

namespace {

/// @brief Largest span of capture brightness, in stops: a frame's Exposure, `B_min − B_i`, may go
/// down to the darkest Exposure and no further.
constexpr double maximumSpread = -static_cast<double>(darkestExposure);

/// @brief Largest difference between two cameras' colour that still counts as one camera.
constexpr float cameraTolerance = 1e-4F;

/// @brief Capture fields a frame's brightness is computed from, in enumeration order.
constexpr std::array<CaptureField, 3> captureFields{CaptureField::ExposureTime,
                                                    CaptureField::FNumber, CaptureField::Iso};

/// @brief Log that passes every diagnostic on and notes an unreadable sidecar.
class SidecarWatch final : public DiagnosticLog {
public:
    /// @param next Log that receives every diagnostic; must outlive this one.
    explicit SidecarWatch(DiagnosticLog& next) : next_(next) {}

    void record(const Diagnostic& diagnostic) override {
        unreadable = unreadable || diagnostic.notice == Notice::SidecarUnreadable;
        next_.record(diagnostic);
    }

    /// @brief Whether a sidecar was reported unreadable.
    bool unreadable = false;

private:
    DiagnosticLog& next_;
};

/// @brief Gives a file's name as UTF-8 text, for a message.
std::string fileNameOf(const std::filesystem::path& path) {
    const std::u8string name = path.filename().u8string();
    return {name.begin(), name.end()};
}

/// @brief Whether two cameras' colour is the same within the tolerance.
bool sameCamera(const CameraNative& a, const CameraNative& b) {
    const auto close = [](float x, float y) { return std::abs(x - y) <= cameraTolerance; };
    return std::ranges::equal(a.toWorking.values, b.toWorking.values, close) &&
           std::ranges::equal(a.daylightScale, b.daylightScale, close);
}

/// @brief Whether a capture lacks a field.
bool lacks(const CaptureExposure& capture, CaptureField field) {
    return std::ranges::find(capture.missing, field) != capture.missing.end();
}

/// @brief Gives the brightness of a capture in stops over the fields not left out.
/// @param capture Capture that records every field not left out.
/// @param leftOut Fields no frame records.
double brightnessOf(const CaptureExposure& capture, std::span<const CaptureField> leftOut) {
    const auto counted = [&](CaptureField field) {
        return std::ranges::find(leftOut, field) == leftOut.end();
    };
    double stops = 0.0;
    if (counted(CaptureField::ExposureTime)) {
        stops += std::log2(capture.exposureTime->value());
    }
    if (counted(CaptureField::Iso)) {
        stops += std::log2(static_cast<double>(*capture.iso));
    }
    if (counted(CaptureField::FNumber)) {
        stops -= 2.0 * std::log2(capture.fNumber->value());
    }
    return stops;
}

/// @brief Lists fields as words: "the f-number", "the shutter time and the ISO".
std::string listOf(std::span<const CaptureField> fields) {
    std::string text;
    for (std::size_t i = 0; i < fields.size(); ++i) {
        if (i > 0) {
            text += i + 1 == fields.size() ? " and " : ", ";
        }
        text += nameOf(fields[i]);
    }
    return text;
}

/// @brief Gives the light the reference is developed under, as rendering resolves it.
///
/// As Shot, and a Custom half left unnamed, are the light the decode applied
/// (::arraw::whiteBalanceDelta).
ColourTemperature referenceLight(const CameraNative& camera, const ColorSettings& color) {
    const ColourTemperature applied = temperatureForGains(camera, camera.appliedMultipliers);
    ColourTemperature light = applied;
    if (color.whiteBalance == WhiteBalanceMode::Custom) {
        light = {color.temperature.value_or(applied.kelvin), color.tint.value_or(applied.tint)};
    }
    light.kelvin = std::clamp(light.kelvin, warmestKelvin, coolestKelvin);
    light.tint = std::clamp(light.tint, -tintLimit, tintLimit);
    return light;
}

/// @brief Adds a notice naming the RAW frames without lens corrections, if there are any.
///
/// A panorama of frames whose vignetting is not corrected may show seams; the user turns the
/// corrections on or accepts it, so this never stops the run.
void noteUncorrectedLenses(FramePlan& plan, std::span<const ToolFrameInput> frames) {
    std::string names;
    for (const ToolFrameInput& frame : frames) {
        const Photo& photo = frame.photo;
        if (std::holds_alternative<CameraNative>(photo.metadata().encoding) &&
            !photo.negative().lens.any()) {
            names += (names.empty() ? "" : ", ") + fileNameOf(photo.path());
        }
    }
    if (!names.empty()) {
        plan.warnings.push_back("no lens corrections on " + names +
                                ": a panorama may show seams; turn them on or accept it");
    }
}

/// @brief Adds the linear checks and the matching to a plan.
void planLinear(FramePlan& plan, ExternalToolKind kind, std::span<const ToolFrameInput> frames) {
    const auto problem = [&](std::size_t frame, FrameProblemReason reason, std::string detail) {
        plan.problems.push_back({frame, reason, std::move(detail)});
    };
    const Photo& reference = frames[plan.reference].photo;
    const auto* referenceCamera = std::get_if<CameraNative>(&reference.metadata().encoding);

    for (std::size_t i = 0; i < frames.size(); ++i) {
        const Photo& photo = frames[i].photo;
        const auto* camera = std::get_if<CameraNative>(&photo.metadata().encoding);
        if (camera == nullptr) {
            problem(i, FrameProblemReason::NotRaw,
                    "linear needs RAW frames: " + fileNameOf(photo.path()) +
                        " is not one; choose apply settings");
        } else if (referenceCamera != nullptr && !sameCamera(*camera, *referenceCamera)) {
            problem(i, FrameProblemReason::DifferentCamera,
                    "frames come from different cameras: " + fileNameOf(photo.path()) + " and " +
                        fileNameOf(reference.path()));
        }
    }

    if (kind == ExternalToolKind::FocusStack) {
        const auto uprightSize = [](const Photo& photo) {
            return croppedSize(photo.metadata().size, photo.metadata().orientation, {});
        };
        const ImageSize wanted = uprightSize(reference);
        for (std::size_t i = 0; i < frames.size(); ++i) {
            const ImageSize size = uprightSize(frames[i].photo);
            if (size.width != wanted.width || size.height != wanted.height) {
                problem(i, FrameProblemReason::SizeMismatch,
                        std::format("a focus stack needs frames of one size: {} is {}×{}, {} is "
                                    "{}×{}",
                                    fileNameOf(frames[i].photo.path()), size.width, size.height,
                                    fileNameOf(reference.path()), wanted.width, wanted.height));
            }
        }
    }

    // Capture exposure: a field no frame records is assumed equal; one some frames lack fails.
    std::vector<CaptureExposure> captures;
    captures.reserve(frames.size());
    for (const ToolFrameInput& frame : frames) {
        captures.push_back(captureExposureOf(frame.exif));
    }
    for (const CaptureField field : captureFields) {
        if (std::ranges::all_of(captures, [&](const auto& c) { return lacks(c, field); })) {
            plan.leftOut.push_back(field);
            plan.warnings.push_back("no frame records " + std::string(nameOf(field)) +
                                    ": assumed equal");
        }
    }
    bool matched = true;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        std::vector<CaptureField> lacking;
        std::ranges::copy_if(captures[i].missing, std::back_inserter(lacking), [&](auto field) {
            return std::ranges::find(plan.leftOut, field) == plan.leftOut.end();
        });
        if (!lacking.empty()) {
            matched = false;
            problem(i, FrameProblemReason::MissingCapture,
                    fileNameOf(frames[i].photo.path()) + " lacks " + listOf(lacking));
        }
    }
    if (!matched) {
        return;
    }

    std::vector<double> brightness;
    brightness.reserve(frames.size());
    for (const CaptureExposure& capture : captures) {
        brightness.push_back(brightnessOf(capture, plan.leftOut));
    }
    const auto darkest =
        static_cast<std::size_t>(std::ranges::min_element(brightness) - brightness.begin());
    const double minimum = brightness[darkest];
    for (std::size_t i = 0; i < frames.size(); ++i) {
        if (brightness[i] - minimum > maximumSpread + 1e-9) {
            problem(i, FrameProblemReason::ExposureSpread,
                    std::format("{} is {:.1f} EV brighter than {}; frames may span at most {} EV",
                                fileNameOf(frames[i].photo.path()), brightness[i] - minimum,
                                fileNameOf(frames[darkest].photo.path()), maximumSpread));
        }
    }
    if (!plan.problems.empty() || referenceCamera == nullptr) {
        return;
    }

    for (const double b : brightness) {
        plan.frameExposure.push_back(minimum - b);
    }
    plan.headroom = brightness[plan.reference] - minimum;
    plan.commonExposure = captures[darkest];
    plan.whiteBalance = referenceLight(*referenceCamera, reference.state().settings.color);

    const double wanted = reference.state().settings.tone.exposure + plan.headroom;
    plan.resultExposure = static_cast<float>(std::clamp(
        wanted, static_cast<double>(darkestExposure), static_cast<double>(brightestExposure)));
    if (wanted < static_cast<double>(darkestExposure) ||
        wanted > static_cast<double>(brightestExposure)) {
        plan.warnings.push_back(std::format(
            "the result's Exposure would be {:+.2f} EV, beyond the range; it is set to {:+.2f} EV",
            wanted, plan.resultExposure));
    }
}

} // namespace

std::string_view nameOf(CaptureField field) {
    switch (field) {
    case CaptureField::ExposureTime:
        return "the shutter time";
    case CaptureField::FNumber:
        return "the f-number";
    case CaptureField::Iso:
        return "the ISO";
    }
    throw std::invalid_argument("unknown capture field");
}

CaptureExposure captureExposureOf(const ExifInfo& exif) {
    const auto positive = [](const std::optional<URational>& value) {
        return value && std::isfinite(value->value()) && value->value() > 0.0
                   ? value
                   : std::optional<URational>{};
    };
    CaptureExposure capture;
    capture.exposureTime = positive(exif.exposureTime);
    capture.fNumber = positive(exif.fNumber);
    if (exif.photographicSensitivity && *exif.photographicSensitivity > 0) {
        capture.iso = exif.photographicSensitivity;
    }
    if (!capture.exposureTime) {
        capture.missing.push_back(CaptureField::ExposureTime);
    }
    if (!capture.fNumber) {
        capture.missing.push_back(CaptureField::FNumber);
    }
    if (!capture.iso) {
        capture.missing.push_back(CaptureField::Iso);
    }
    if (capture.missing.empty()) {
        capture.brightness = brightnessOf(capture, {});
    }
    return capture;
}

ToolFrameInput openFrame(FrameMode mode, const std::filesystem::path& path,
                         const std::optional<OpenDocument>& document, DiagnosticLog& log) {
    SidecarWatch watch(log);
    const bool ownSettings = mode == FrameMode::ApplySettings || mode == FrameMode::Linear;
    std::optional<Photo> photo;
    if (!ownSettings) {
        photo.emplace(path, readImageMetadata(path, watch));
    } else if (document) {
        photo = document->photo;
    } else {
        photo = openPhoto(path, watch);
    }
    ToolFrameInput frame{.photo = std::move(*photo), .sidecarUnreadable = watch.unreadable};
    if (mode == FrameMode::Linear) {
        frame.exif = readExif(path, watch);
    }
    return frame;
}

FramePlan planFrames(FrameMode mode, ExternalToolKind kind, std::span<const ToolFrameInput> frames,
                     std::size_t reference) {
    if (frames.empty()) {
        throw std::invalid_argument("a run needs at least one frame");
    }
    if (reference >= frames.size()) {
        throw std::invalid_argument("the reference is not one of the frames");
    }
    FramePlan plan{.mode = mode, .reference = reference};
    for (const ToolFrameInput& frame : frames) {
        plan.frames.push_back(frame.photo.path());
    }
    if (mode == FrameMode::ApplySettings || mode == FrameMode::Linear) {
        for (std::size_t i = 0; i < frames.size(); ++i) {
            if (frames[i].sidecarUnreadable) {
                plan.problems.push_back(
                    {i, FrameProblemReason::SidecarUnreadable,
                     "the sidecar of " + fileNameOf(frames[i].photo.path()) +
                         " could not be read, so its edits would not be applied"});
            }
        }
    }
    if (kind == ExternalToolKind::Panorama &&
        (mode == FrameMode::ApplySettings || mode == FrameMode::Linear)) {
        noteUncorrectedLenses(plan, frames);
    }
    if (mode == FrameMode::Linear) {
        planLinear(plan, kind, frames);
    }
    return plan;
}

Photo toolFrame(const Photo& frame, const FramePlan& plan) {
    if (plan.mode != FrameMode::Linear) {
        return frame;
    }
    if (!plan.ready()) {
        throw std::invalid_argument("a plan with problems hands over no frames");
    }
    const auto found = std::ranges::find_if(plan.frames, [&](const std::filesystem::path& path) {
        return path.lexically_normal() == frame.path().lexically_normal();
    });
    if (found == plan.frames.end()) {
        throw std::invalid_argument("the frame " + fileNameOf(frame.path()) +
                                    " is not in the plan");
    }
    const auto index = static_cast<std::size_t>(found - plan.frames.begin());

    // Everything reset, then the frame's own noise reduction, lens corrections and demosaic.
    const Photo reset = frame.with(resetState(frame.state(), frame.metadata().encoding));
    constexpr std::array<CopySection, 3> ownSections{CopySection::NoiseReduction,
                                                     CopySection::Demosaic, CopySection::Lens};
    AppliedCopiedSettings own = withCopiedSettings(reset, copiedSettingsOf(frame), ownSections);

    ColorSettings& color = own.state.settings.color;
    color.whiteBalance = WhiteBalanceMode::Custom;
    color.temperature = plan.whiteBalance.kelvin;
    color.tint = plan.whiteBalance.tint;
    own.state.settings.tone.exposure =
        std::clamp(static_cast<float>(plan.frameExposure[index]), darkestExposure, 0.0F);
    return reset.with(std::move(own.state)).with(own.negative);
}

ExportSpec frameSpecOf(FrameMode mode, const ExternalTool& tool) {
    ExportSettings settings{.format = ImageFileFormat::Tiff,
                            .captureInfo = true,
                            .location = false,
                            .descriptive = false};
    switch (mode) {
    case FrameMode::Original:
        throw std::invalid_argument("original hands over the files: nothing is rendered");
    case FrameMode::IgnoreSettings:
    case FrameMode::ApplySettings:
        settings.encoding = NamedEncoding::AdobeRgb;
        settings.sixteenBit = true;
        break;
    case FrameMode::Linear:
        settings.linear = true;
        settings.floatSamples = tool.linearDepth == 32;
        break;
    }
    settings = canonical(settings);
    validate(settings);
    ExportSpec spec = exportSpecOf(settings);
    spec.useSidecars = mode != FrameMode::IgnoreSettings;
    spec.snapshot = std::nullopt;
    spec.filter = {};
    spec.collisions = CollisionPolicy::Refuse;
    return spec;
}

namespace {

/// @brief Thrown inside a run to end it with a failure.
struct RunFailed {
    /// @brief Sentence for the user that says what failed.
    std::string message;

    /// @brief Position of the step that failed, if one did.
    std::optional<std::size_t> step;
};

/// @brief Thrown inside a run to end it by a cancellation.
struct RunCancelled {};

/// @brief Bytes of a mebibyte, for a message.
constexpr std::uintmax_t mebibyte = 1024 * 1024;

/// @brief Gives a path as UTF-8 text.
std::string textOf(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return {text.begin(), text.end()};
}

/// @brief Gives the name a frame has in the working folder.
std::string frameNameOf(FrameMode mode, std::size_t index, const std::filesystem::path& source) {
    const std::string extension = mode == FrameMode::Original ? textOf(source.extension()) : ".tif";
    return std::format("frame-{:03}{}", index + 1, extension);
}

/// @brief Bytes a rendered frame takes, and its pixels, before it exists.
struct FrameCost {
    std::uintmax_t bytes = 0;
    std::uintmax_t pixels = 0;
};

/// @brief What the frames of a run will take: in the working folder, and as the result.
struct SpaceNeeded {
    std::uintmax_t workdir = 0;
    std::uintmax_t destination = 0;
};

/// @brief Estimates the space of a run, as the plan's step 2 says.
SpaceNeeded estimateSpace(const ExternalToolJob& job, FrameMode mode,
                          std::span<const ToolFrameInput> opened) {
    std::vector<FrameCost> costs;
    for (std::size_t i = 0; i < job.frames.size(); ++i) {
        if (mode == FrameMode::Original) {
            std::error_code ignored;
            // Approximated from file sizes; transparency (+2 or +4 bytes per pixel) is not counted
            // because ImageMetadata does not report it.
            const std::uintmax_t size = std::filesystem::file_size(job.frames[i], ignored);
            costs.push_back({ignored ? 0 : size, ignored ? 0 : size / 6});
        } else {
            const ImageMetadata& metadata = opened[i].photo.metadata();
            const ImageSize upright = croppedSize(metadata.size, metadata.orientation, {});
            const std::uintmax_t pixels =
                static_cast<std::uintmax_t>(upright.width) * upright.height;
            // Three samples of 2 bytes, or of 4 for float linear frames.
            const std::uintmax_t perPixel =
                mode == FrameMode::Linear && job.tool.linearDepth == 32 ? 12 : 6;
            costs.push_back({pixels * perPixel, pixels});
        }
    }
    std::uintmax_t sum = 0;
    std::uintmax_t sumPixels = 0;
    std::uintmax_t largest = 0;
    for (const FrameCost& cost : costs) {
        sum += cost.bytes;
        sumPixels += cost.pixels;
        largest = std::max(largest, cost.pixels);
    }
    const std::uintmax_t factor = job.tool.kind == ExternalToolKind::Panorama     ? 4
                                  : job.tool.kind == ExternalToolKind::FocusStack ? 3
                                                                                  : 2;
    return {.workdir = sum * factor,
            .destination = 6 * (job.tool.kind == ExternalToolKind::Panorama ? sumPixels : largest)};
}

/// @brief Makes a fresh working folder under a root.
std::filesystem::path makeWorkdir(const std::filesystem::path& root) {
    std::filesystem::path base = root.empty() ? std::filesystem::temp_directory_path() : root;
    std::filesystem::create_directories(base);
    std::random_device random;
    for (int attempt = 0; attempt < 100; ++attempt) {
        const std::filesystem::path folder = base / std::format("arraw-tool-{:08x}", random());
        if (std::filesystem::create_directory(folder)) {
            std::error_code
                ignored; // The folder exists; it must not be orphaned by a failure here.
            std::filesystem::permissions(folder, std::filesystem::perms::owner_all,
                                         std::filesystem::perm_options::replace, ignored);
            return folder;
        }
    }
    throw std::runtime_error("no free name for a working folder in " + textOf(base));
}

/// @brief State of one run, and its stages.
class ToolRun {
public:
    /// @brief Prepares a run.
    /// @param job What to run; must outlive the run.
    /// @param mode Mode of the run, valid for the tool.
    /// @param onProgress Receives the progress; may be empty.
    /// @param log Where the diagnostics of the frames go.
    /// @param cancel Channel to cancel by, or null.
    ToolRun(const ExternalToolJob& job, FrameMode mode,
            const std::function<void(const ToolProgress&)>& onProgress, DiagnosticLog& log,
            ProgressChannel* cancel)
        : job_(job), mode_(mode), onProgress_(onProgress), log_(log), cancel_(cancel) {}

    /// @brief Runs every stage, keeping the working folder on any failure.
    /// @return What came of the run; nothing is thrown.
    ExternalToolResult run() {
        try {
            prepare();
            handOver();
            runSteps();
            importResult();
        } catch (const RunFailed& failure) {
            result_.error = failure.message;
            result_.failedStep = failure.step;
        } catch (const RunCancelled&) {
            result_.cancelled = true;
        } catch (const std::exception& problem) {
            result_.error = problem.what();
        }
        finish();
        return std::move(result_);
    }

private:
    /// @brief Throws RunCancelled when the run was cancelled.
    void checkCancelled() const {
        if (cancel_ != nullptr && cancel_->cancelled()) {
            throw RunCancelled{};
        }
    }

    /// @brief Reports the progress, if anyone listens.
    void report(ToolPhase phase, std::size_t index, std::size_t count, std::string label,
                double fraction) const {
        if (onProgress_) {
            onProgress_({phase, index, count, std::move(label), fraction});
        }
    }

    /// @brief Opens and checks the frames, then makes the working folder and checks the space.
    void prepare() {
        for (const ProgramLocation& program : job_.programs) {
            if (!program.found()) {
                throw RunFailed{"the program " + program.program + " was not found", {}};
            }
        }
        for (const std::filesystem::path& frame : job_.frames) {
            std::error_code error;
            if (!std::filesystem::is_regular_file(frame, error)) {
                throw RunFailed{"cannot read " + textOf(frame), {}};
            }
        }
        if (mode_ != FrameMode::Original) {
            for (const std::filesystem::path& frame : job_.frames) {
                const bool isDocument =
                    job_.document && pathKey(job_.document->photo.path()) == pathKey(frame);
                opened_.push_back(
                    openFrame(mode_, frame, isDocument ? job_.document : std::nullopt, log_));
            }
            plan_ = planFrames(mode_, job_.tool.kind, opened_, job_.reference);
            if (!plan_.ready()) {
                result_.problems = plan_.problems;
                throw RunFailed{plan_.problems.front().detail, {}};
            }
            result_.warnings = plan_.warnings;
        }
        checkCancelled();

        const SpaceNeeded need = estimateSpace(job_, mode_, opened_);
        const std::filesystem::path destination = destinationFolder();
        for (const auto& [folder, bytes] :
             {std::pair{workRoot(), need.workdir}, std::pair{destination, need.destination}}) {
            std::error_code error;
            const std::uintmax_t free = job_.freeSpace
                                            ? job_.freeSpace(folder)
                                            : std::filesystem::space(folder, error).available;
            if (!error && free < bytes) {
                throw RunFailed{
                    std::format("not enough free space in {}: about {} MB needed, {} MB "
                                "available",
                                textOf(folder), (bytes + mebibyte - 1) / mebibyte, free / mebibyte),
                    {}};
            }
        }
        workdir_ = makeWorkdir(job_.workRoot);
        result_.log = workdir_ / "tool.log";
    }

    /// @brief Gives the folder the working folder is made in, as far as it exists.
    std::filesystem::path workRoot() const {
        std::error_code error;
        std::filesystem::path root =
            job_.workRoot.empty() ? std::filesystem::temp_directory_path(error) : job_.workRoot;
        while (!root.empty() && !std::filesystem::exists(root, error) && root.has_parent_path() &&
               root.parent_path() != root) {
            root = root.parent_path();
        }
        return root.empty() ? std::filesystem::path(".") : root;
    }

    /// @brief Gives the folder the result is placed in, the first source's.
    std::filesystem::path destinationFolder() const {
        const std::filesystem::path parent = job_.frames.front().parent_path();
        return parent.empty() ? std::filesystem::path(".") : parent;
    }

    /// @brief Copies or renders the frames into the working folder.
    void handOver() {
        const std::size_t count = job_.frames.size();
        for (std::size_t i = 0; i < count; ++i) {
            names_.push_back(frameNameOf(mode_, i, job_.frames[i]));
        }
        if (mode_ == FrameMode::Original) {
            for (std::size_t i = 0; i < count; ++i) {
                checkCancelled();
                report(ToolPhase::HandingOver, i, count, fileNameOf(job_.frames[i]),
                       static_cast<double>(i) / static_cast<double>(count));
                std::error_code error;
                std::filesystem::copy_file(job_.frames[i], workdir_ / names_[i],
                                           std::filesystem::copy_options::none, error);
                if (error) {
                    throw RunFailed{
                        "cannot copy " + textOf(job_.frames[i]) + ": " + error.message(), {}};
                }
            }
            report(ToolPhase::HandingOver, count - 1, count, fileNameOf(job_.frames.back()), 1.0);
            return;
        }

        const bool linear = mode_ == FrameMode::Linear;
        std::vector<ExportItem> items;
        for (std::size_t i = 0; i < count; ++i) {
            const bool isDocument = (mode_ == FrameMode::ApplySettings || linear) &&
                                    job_.document &&
                                    pathKey(job_.document->photo.path()) == pathKey(job_.frames[i]);
            items.push_back({.input = job_.frames[i],
                             .document = isDocument ? job_.document : std::nullopt,
                             .pixels = std::nullopt,
                             .destination = workdir_ / names_[i],
                             .companions = {},
                             .captureOverrides = linear ? linearOverridesOf(opened_[i].photo)
                                                        : CaptureOverrides{}});
        }
        ExportSpec spec = frameSpecOf(mode_, job_.tool);
        if (linear) {
            // Each frame matched as the plan says; the batch opens it as openFrame did.
            spec.edit = [this](Photo photo, DiagnosticLog&) { return toolFrame(photo, plan_); };
        }
        const ExportBatchCallbacks callbacks{.onProgress = [&](std::size_t index, std::size_t total,
                                                               const Progress& progress) {
            report(ToolPhase::HandingOver, index, total, fileNameOf(job_.frames[index]),
                   (static_cast<double>(index) + progress.fraction) / static_cast<double>(total));
        }};
        ExportBatchResult batch;
        {
            // The device lives for this phase only: the tool then has the memory.
            Renderer renderer(job_.devicePolicy, job_.deviceFactory);
            batch = runExportBatch(items, spec, renderer, callbacks, log_, cancel_);
        }
        result_.frames = batch.files;
        for (const ExportFileResult& file : batch.files) {
            result_.warnings.insert(result_.warnings.end(), file.warnings.begin(),
                                    file.warnings.end());
        }
        checkCancelled();
        for (const ExportFileResult& file : batch.files) {
            if (file.status == ExportStatus::Cancelled) {
                throw RunCancelled{};
            }
            if (file.status != ExportStatus::Written) {
                throw RunFailed{"could not hand over " + fileNameOf(file.input) + ": " +
                                    (file.error.empty() ? "not written" : file.error),
                                {}};
            }
        }
    }

    /// @brief Lists the files of the working folder that match a pattern.
    std::vector<std::string> listFiles(std::string_view pattern) const {
        std::vector<std::string> names;
        for (const auto& entry : std::filesystem::directory_iterator(workdir_)) {
            const std::string name = fileNameOf(entry.path());
            if (entry.is_regular_file() && patternMatches(pattern, name)) {
                names.push_back(name);
            }
        }
        return names;
    }

    /// @brief Runs the steps of the tool in order.
    void runSteps() {
        const Placeholders placeholders{.inputs = names_,
                                        .first = names_.front(),
                                        .output = resultName(job_.tool, mode_),
                                        .workdir = textOf(workdir_)};
        const std::size_t count = job_.tool.steps.size();
        for (std::size_t i = 0; i < count; ++i) {
            checkCancelled();
            std::vector<std::string> argv;
            try {
                argv = expandStep(job_.tool.steps[i], placeholders,
                                  [this](std::string_view pattern) { return listFiles(pattern); });
            } catch (const std::exception& problem) {
                throw RunFailed{
                    std::format("step {} could not be prepared: {}", i + 1, problem.what()), i};
            }
            const std::string program = argv.front();
            report(ToolPhase::Running, i, count, program,
                   static_cast<double>(i) / static_cast<double>(count));
            for (const ProgramLocation& location : job_.programs) {
                if (location.program == program && location.found()) {
                    argv.front() = textOf(location.path);
                }
            }
            const ToolStepResult step = runToolStep(argv, workdir_, result_.log, cancel_);
            if (step.cancelled) {
                throw RunCancelled{};
            }
            if (!step.succeeded()) {
                std::string message =
                    std::format("step {} ({}) failed: {}", i + 1, program,
                                step.error.empty() ? "it did not succeed" : step.error);
                if (!step.logTail.empty()) {
                    message += "\n" + step.logTail;
                }
                message += "\nThe working folder " + textOf(workdir_) + " is kept; the log is " +
                           textOf(result_.log);
                throw RunFailed{message, i};
            }
        }
    }

    /// @brief Gives the darkest frame's exposure as capture facts.
    CaptureOverrides commonExposureOverrides() const {
        CaptureOverrides overrides;
        overrides.exposureTime = plan_.commonExposure.exposureTime;
        overrides.fNumber = plan_.commonExposure.fNumber;
        overrides.iso = plan_.commonExposure.iso;
        return overrides;
    }

    /// @brief Gives the capture facts a linear frame's file records instead of its own.
    ///
    /// The darkest frame's exposure, which every frame now has, so that a tool that reads the
    /// exposure (`pto_gen`) does not correct the frames a second time; and the 35 mm focal length
    /// from the lens recorded for the frame when its file has none, so that a tool can tell the
    /// field of view.
    CaptureOverrides linearOverridesOf(const Photo& frame) const {
        CaptureOverrides overrides = commonExposureOverrides();
        const LensFacts& facts = frame.metadata().lens;
        const std::optional<RecordedLens>& lens = frame.negative().lens.lens;
        if (!facts.focalLength35 && facts.focalLength && lens && std::isfinite(lens->cropFactor)) {
            const double focal35 = std::round(*facts.focalLength * lens->cropFactor);
            if (focal35 >= 1.0 && focal35 <= 65535.0) {
                overrides.focalLength35mm = static_cast<std::uint16_t>(focal35);
            }
        }
        return overrides;
    }

    /// @brief Turns the tool's linear output into the result's DNG, in the working folder.
    ///
    /// The output is read in the reference frame's linear encoding (its camera, the common white
    /// balance in the pixels), then written with the reference's capture metadata, the darkest
    /// frame's exposure (the one its pixels have) and BaselineExposure `E_ref + h`. Transparent
    /// pixels become black.
    /// @param output The tool's output, a linear TIFF.
    /// @return The DNG.
    std::filesystem::path writeLinearResult(const std::filesystem::path& output) {
        report(ToolPhase::Importing, 0, 1, fileNameOf(output), 0.0);
        const Photo& reference = opened_[job_.reference].photo;
        const std::filesystem::path dng = workdir_ / "result.dng";
        try {
            const CameraNative encoding = linearEncodingOf(reference.metadata().encoding,
                                                           toolFrame(reference, plan_).state());
            const ImageBuffer image = readLinearTiff(output, encoding);
            checkCancelled();
            const ExportOptions options{
                .format = ImageFileFormat::Dng,
                .bitDepth = 16,
                .baselineExposure = reference.state().settings.tone.exposure + plan_.headroom};
            ExportMetadata metadata;
            metadata.source = reference.path();
            metadata.selection = {.capture = true, .location = false, .descriptive = false};
            metadata.useSidecar = false;
            metadata.overrides = commonExposureOverrides();
            exportImage(image, dng, options, metadata, log_);
        } catch (const std::exception& problem) {
            throw RunFailed{"the tool's result " + fileNameOf(output) +
                                " could not be made a DNG: " + problem.what() + "; the log is " +
                                textOf(result_.log),
                            {}};
        }
        return dng;
    }

    /// @brief Gives the develop state a linear result starts with.
    ///
    /// Its defaults with the Exposure `E_ref + h` (within the range), the reference's base look,
    /// and noise reduction off, since the frames had theirs. The white balance stays As Shot, the
    /// reference's through the DNG's neutral; lens corrections stay off.
    /// @param encoding Encoding of the result as read back.
    DevelopState initialLinearState(const ColorEncoding& encoding) const {
        DevelopState state = defaultStateFor(encoding);
        state.settings.tone.exposure = plan_.resultExposure;
        state.settings.tone.baseLook = opened_[job_.reference].photo.state().settings.tone.baseLook;
        state.settings.noiseReduction = {};
        return state;
    }

    /// @brief Checks the tool's output, places it beside the first source and records its origin.
    void importResult() {
        checkCancelled();
        const std::filesystem::path output = workdir_ / resultName(job_.tool, mode_);
        std::error_code error;
        if (!std::filesystem::is_regular_file(output, error)) {
            throw RunFailed{"the tool did not write its result, " + fileNameOf(output) +
                                "; the log is " + textOf(result_.log),
                            {}};
        }
        const bool linear = mode_ == FrameMode::Linear;
        const std::filesystem::path file = linear ? writeLinearResult(output) : output;

        const std::filesystem::path& first = job_.frames.front();
        std::filesystem::path placed;
        try {
            placed =
                placeResult(file, destinationFolder(), textOf(first.stem()), job_.tool.resultSuffix,
                            linear ? "dng" : job_.tool.resultExtension);
        } catch (const std::exception& problem) {
            throw RunFailed{std::string("the result could not be placed: ") + problem.what(), {}};
        }
        result_.result = placed;
        report(ToolPhase::Importing, 0, 1, fileNameOf(placed), 0.0);

        try {
            Provenance provenance{.tool = job_.tool.name};
            for (const std::filesystem::path& frame : job_.frames) {
                provenance.sources.push_back(std::filesystem::absolute(frame));
            }
            ImageMetadata metadata = readImageMetadata(placed);
            if (linear) {
                DevelopState state = initialLinearState(metadata.encoding);
                writeResultSidecar(Photo(placed, std::move(metadata), std::move(state)), provenance,
                                   true);
            } else {
                writeResultSidecar(Photo(placed, std::move(metadata)), provenance, false);
            }
        } catch (const std::exception& problem) {
            result_.warnings.push_back("the result " + fileNameOf(placed) +
                                       " has no sidecar, so no provenance: " + problem.what());
        }
        report(ToolPhase::Importing, 0, 1, fileNameOf(placed), 1.0);
    }

    /// @brief Deletes the working folder unless it stays, and says what remains.
    void finish() {
        if (workdir_.empty()) {
            result_.log.clear();
            return;
        }
        const bool failed = !result_.error.empty();
        if (failed || job_.keepWorkdir) {
            result_.workdir = workdir_;
            return;
        }
        std::error_code error;
        std::filesystem::remove_all(workdir_, error);
        std::size_t left = 0;
        if (std::filesystem::exists(workdir_, error)) {
            for (auto it = std::filesystem::recursive_directory_iterator(workdir_, error);
                 !error && it != std::filesystem::recursive_directory_iterator();
                 it.increment(error)) {
                ++left;
            }
            result_.warnings.push_back(std::format("the working folder {} could not be deleted; {} "
                                                   "entries are left in it",
                                                   textOf(workdir_), left));
            result_.workdir = workdir_;
        } else {
            result_.log.clear();
        }
    }

    const ExternalToolJob& job_;
    FrameMode mode_;
    const std::function<void(const ToolProgress&)>& onProgress_;
    DiagnosticLog& log_;
    ProgressChannel* cancel_;
    ExternalToolResult result_;
    std::vector<ToolFrameInput> opened_;
    FramePlan plan_;
    std::vector<std::string> names_;
    std::filesystem::path workdir_;
};

} // namespace

ExternalToolResult runExternalTool(const ExternalToolJob& job,
                                   const std::function<void(const ToolProgress&)>& onProgress,
                                   DiagnosticLog& log, ProgressChannel* cancel) {
    if (const std::vector<std::string> problems = validateTool(job.tool); !problems.empty()) {
        throw std::invalid_argument("the tool is invalid: " + problems.front());
    }
    const FrameMode mode = job.mode.value_or(job.tool.defaultMode);
    if (std::ranges::find(job.tool.modes, mode) == job.tool.modes.end()) {
        throw std::invalid_argument("the tool " + job.tool.name + " does not accept the mode " +
                                    std::string(tokenOf(mode)));
    }
    if (std::cmp_less(job.frames.size(), minimumFrames(job.tool.kind))) {
        throw std::invalid_argument(std::format("the tool {} needs at least {} frames",
                                                job.tool.name, minimumFrames(job.tool.kind)));
    }
    if (job.reference >= job.frames.size()) {
        throw std::invalid_argument("the reference is not one of the frames");
    }
    FilesByKey seen;
    for (const std::filesystem::path& frame : job.frames) {
        if (sameFileIn(frame, seen)) {
            throw std::invalid_argument("the frame " + textOf(frame) + " is given twice");
        }
        seen.emplace(pathKey(frame), frame);
    }
    return ToolRun(job, mode, onProgress, log, cancel).run();
}

} // namespace arraw
