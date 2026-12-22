#include <Develop.h>
#include <DevelopState.h>
#include <Edits.h>
#include <ExportSettings.h>
#include <ExternalToolRun.h>
#include <ImageImport.h>
#include <ToneSettings.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <iterator>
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

} // namespace arraw
