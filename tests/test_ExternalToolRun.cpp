#include "ProcessingPlan.h"
#include "support/Fixtures.h"
#include "support/LocalAdjustmentStates.h"
#include "support/SpotStates.h"
#include "support/TempDir.h"

#include <DevelopState.h>
#include <EditSession.h>
#include <ExifInfo.h>
#include <ExportBatch.h>
#include <ExternalToolRun.h>
#include <ExternalTools.h>
#include <ImageImport.h>
#include <NegativeSettings.h>
#include <Photo.h>
#include <PhotoMarks.h>
#include <Sidecar.h>
#include <Snapshots.h>
#include <ToneSettings.h>
#include <WhiteBalance.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

using namespace arraw;
namespace fs = std::filesystem;
using Catch::Approx;

namespace {

/// @brief What a RAW fixture declares: a camera, its colour and its white balance.
ImageMetadata rawMetadata(const char* name = "linear-32x24-neutral.dng") {
    return readImageMetadata(test::fixture(name));
}

/// @brief The camera of a RAW's metadata.
const CameraNative& cameraOf(const ImageMetadata& metadata) {
    return std::get<CameraNative>(metadata.encoding);
}

/// @brief EXIF that records an exposure, each field optional.
/// @param perSecond Shutter time as 1/perSecond seconds, absent when zero.
/// @param fNumber f-number in tenths, absent when zero.
/// @param iso ISO speed, absent when zero.
ExifInfo exposure(std::uint32_t perSecond, std::uint32_t fNumberTenths, std::uint32_t iso) {
    ExifInfo exif;
    if (perSecond > 0) {
        exif.exposureTime = URational{1, perSecond};
    }
    if (fNumberTenths > 0) {
        exif.fNumber = URational{fNumberTenths, 10};
    }
    if (iso > 0) {
        exif.photographicSensitivity = iso;
    }
    return exif;
}

/// @brief A frame named @p name, read as linear mode reads it.
ToolFrameInput frame(const std::string& name, const ExifInfo& exif,
                     const ImageMetadata& metadata = rawMetadata(), DevelopState state = {}) {
    return {.photo = Photo(name, metadata, std::move(state)), .exif = exif};
}

/// @brief Whether a plan holds a problem of a reason for a frame.
bool hasProblem(const FramePlan& plan, std::size_t frame, FrameProblemReason reason) {
    return std::ranges::any_of(plan.problems, [&](const FrameProblem& problem) {
        return problem.frame == frame && problem.reason == reason;
    });
}

/// @brief The problem of a reason for a frame; fails the test when there is none.
const FrameProblem& problemOf(const FramePlan& plan, std::size_t frame, FrameProblemReason reason) {
    const auto found = std::ranges::find_if(plan.problems, [&](const FrameProblem& problem) {
        return problem.frame == frame && problem.reason == reason;
    });
    REQUIRE(found != plan.problems.end());
    return *found;
}

/// @brief A plan of linear frames for a custom tool, which checks every frame as a panorama does
/// but warns of no missing lens corrections.
FramePlan linearPlan(const std::vector<ToolFrameInput>& frames, std::size_t reference = 0) {
    return planFrames(FrameMode::Linear, ExternalToolKind::Custom, frames, reference);
}

/// @brief Gives a RAW frame's negative with its vignetting corrected.
NegativeSettings corrected(const ImageMetadata& metadata) {
    NegativeSettings negative = defaultNegativeFor(metadata);
    negative.lens.vignettingAmount = profileVignettingAmount;
    return negative;
}

/// @brief A custom tool with a linear depth.
ExternalTool toolOfDepth(int depth) {
    ExternalTool tool;
    tool.linearDepth = depth;
    return tool;
}

/// @brief Makes a state with an exposure and nothing else changed.
DevelopState exposed(float exposure) {
    DevelopState state;
    state.settings.tone.exposure = exposure;
    return state;
}

} // namespace

TEST_CASE("Capture brightness is log2(t·ISO/N²), and a missing field is named", "[tools][frames]") {
    // 1/100 s at f/4 and ISO 400: 0.01 × 400 / 16 = 0.25, two stops below 1.
    const CaptureExposure capture = captureExposureOf(exposure(100, 40, 400));
    REQUIRE(capture.missing.empty());
    REQUIRE(capture.brightness.has_value());
    CHECK(*capture.brightness == Approx(-2.0));
    CHECK(capture.exposureTime == URational{1, 100});
    CHECK(capture.fNumber == URational{40, 10});
    CHECK(capture.iso == 400U);

    const CaptureExposure noAperture = captureExposureOf(exposure(100, 0, 400));
    CHECK(noAperture.missing == std::vector{CaptureField::FNumber});
    CHECK_FALSE(noAperture.brightness.has_value());
    CHECK(nameOf(CaptureField::FNumber) == "the f-number");

    // Recorded but meaningless counts as missing: a zero ISO and an undefined fraction.
    ExifInfo broken = exposure(0, 40, 0);
    broken.exposureTime = URational{1, 0};
    CHECK(captureExposureOf(broken).missing ==
          std::vector{CaptureField::ExposureTime, CaptureField::Iso});
    CHECK(captureExposureOf(ExifInfo{}).missing.size() == 3);
}

TEST_CASE("A field no frame records is left out with a warning; one missing from some frames "
          "fails",
          "[tools][frames]") {
    SECTION("No frame records the f-number") {
        const FramePlan plan =
            linearPlan({frame("a.dng", exposure(100, 0, 100)), frame("b.dng", exposure(50, 0, 100)),
                        frame("c.dng", exposure(100, 0, 200))});
        REQUIRE(plan.ready());
        CHECK(plan.leftOut == std::vector{CaptureField::FNumber});
        REQUIRE(plan.warnings.size() == 1);
        CHECK(plan.warnings.front() == "no frame records the f-number: assumed equal");
        // Matched by shutter time and ISO alone.
        REQUIRE(plan.frameExposure.size() == 3);
        CHECK(plan.frameExposure[0] == Approx(0.0).margin(1e-9));
        CHECK(plan.frameExposure[1] == Approx(-1.0));
        CHECK(plan.frameExposure[2] == Approx(-1.0));
    }
    SECTION("One frame lacks the f-number") {
        const FramePlan plan = linearPlan(
            {frame("a.dng", exposure(100, 40, 100)), frame("b.dng", exposure(100, 0, 100))});
        CHECK_FALSE(plan.ready());
        CHECK(plan.leftOut.empty());
        CHECK(problemOf(plan, 1, FrameProblemReason::MissingCapture).detail ==
              "b.dng lacks the f-number");
        CHECK(plan.frameExposure.empty());
    }
}

TEST_CASE("Frames one stop apart get Exposures 0 and −1, and the headroom is the reference's "
          "distance from the darkest",
          "[tools][frames]") {
    // a is the darker: 1/100 s; b is a stop brighter: 1/50 s.
    const std::vector frames{frame("a.dng", exposure(100, 80, 200)),
                             frame("b.dng", exposure(50, 80, 200))};

    const FramePlan atBright = linearPlan(frames, 1);
    REQUIRE(atBright.ready());
    REQUIRE(atBright.frameExposure.size() == 2);
    CHECK(atBright.frameExposure[0] == Approx(0.0));
    CHECK(atBright.frameExposure[1] == Approx(-1.0));
    CHECK(atBright.headroom == Approx(1.0));
    CHECK(atBright.resultExposure == Approx(1.0));
    // Every frame now has the darkest frame's exposure.
    CHECK(atBright.commonExposure.exposureTime == URational{1, 100});
    CHECK(atBright.commonExposure.fNumber == URational{80, 10});
    CHECK(atBright.commonExposure.iso == 200U);

    const FramePlan atDark = linearPlan(frames, 0);
    REQUIRE(atDark.ready());
    CHECK(atDark.frameExposure == atBright.frameExposure);
    CHECK(atDark.headroom == Approx(0.0));

    // Aperture and ISO count as well: about a stop wider and a stop less sensitive cancel out
    // (f/5.6 is 1.03 stops wider than f/8).
    const FramePlan mixed = linearPlan(
        {frame("a.dng", exposure(100, 80, 200)), frame("b.dng", exposure(100, 56, 100))});
    REQUIRE(mixed.ready());
    CHECK(mixed.frameExposure[0] == Approx(0.0));
    CHECK(mixed.frameExposure[1] == Approx(-0.0292).margin(0.001));
}

TEST_CASE("Equal exposures give every frame 0 and no headroom", "[tools][frames]") {
    const FramePlan plan =
        linearPlan({frame("a.dng", exposure(60, 56, 400)), frame("b.dng", exposure(60, 56, 400)),
                    frame("c.dng", exposure(60, 56, 400))},
                   2);
    REQUIRE(plan.ready());
    CHECK(plan.frameExposure == std::vector{0.0, 0.0, 0.0});
    CHECK(plan.headroom == 0.0);
    CHECK(plan.resultExposure == 0.0F);
    CHECK(plan.warnings.empty());
}

TEST_CASE("The result's Exposure is the reference's plus the headroom, clamped with a warning",
          "[tools][frames]") {
    const ExifInfo darker = exposure(100, 80, 200);
    const ExifInfo brighter = exposure(50, 80, 200);

    const FramePlan plan = linearPlan(
        {frame("a.dng", darker), frame("b.dng", brighter, rawMetadata(), exposed(0.5F))}, 1);
    REQUIRE(plan.ready());
    CHECK(plan.resultExposure == Approx(1.5));
    CHECK(plan.warnings.empty());

    const FramePlan clamped = linearPlan(
        {frame("a.dng", darker), frame("b.dng", brighter, rawMetadata(), exposed(4.5F))}, 1);
    REQUIRE(clamped.ready());
    CHECK(clamped.resultExposure == brightestExposure);
    REQUIRE(clamped.warnings.size() == 1);
    CHECK(clamped.warnings.front().find("+5.50 EV") != std::string::npos);
    CHECK(clamped.warnings.front().find("set to +5.00 EV") != std::string::npos);
}

TEST_CASE("A result's Exposure within the range gives no warning, whatever its headroom",
          "[tools][frames]") {
    // 1/60 s against 1/100 s: log2(100/60) stops, which a float does not hold exactly.
    const float referenceExposure = 0.3F;
    const FramePlan plan = linearPlan(
        {frame("a.dng", exposure(60, 80, 200), rawMetadata(), exposed(referenceExposure)),
         frame("b.dng", exposure(100, 80, 200))},
        0);
    REQUIRE(plan.ready());
    CHECK(plan.headroom == Approx(std::log2(100.0 / 60.0)));
    CHECK(plan.resultExposure == Approx(referenceExposure + std::log2(100.0 / 60.0)));
    CHECK(plan.warnings.empty());
}

TEST_CASE("A frame without an f-number fails preflight, naming it", "[tools][frames]") {
    const FramePlan plan =
        linearPlan({frame("a.dng", exposure(100, 40, 100)), frame("b.dng", exposure(100, 40, 100)),
                    frame("c.dng", exposure(100, 0, 0))});
    REQUIRE(plan.problems.size() == 1);
    CHECK(problemOf(plan, 2, FrameProblemReason::MissingCapture).detail ==
          "c.dng lacks the f-number and the ISO");
}

TEST_CASE("A JPEG fails linear preflight; frames of two cameras fail it", "[tools][frames]") {
    const ExifInfo exif = exposure(100, 40, 100);
    SECTION("Not a RAW") {
        const ImageMetadata png = readImageMetadata(test::fixture("testcard-61x41-srgb8.png"));
        const FramePlan plan = linearPlan({frame("a.dng", exif), frame("b.jpg", exif, png)});
        CHECK(problemOf(plan, 1, FrameProblemReason::NotRaw).detail ==
              "linear needs RAW frames: b.jpg is not one; choose apply settings");
        // The same frames go in a rendered mode.
        CHECK(planFrames(FrameMode::ApplySettings, ExternalToolKind::Panorama,
                         std::vector{frame("a.dng", exif), frame("b.jpg", exif, png)}, 0)
                  .ready());
    }
    SECTION("Two cameras") {
        ImageMetadata other = rawMetadata();
        std::get<CameraNative>(other.encoding).toWorking.values[0] += 0.01F;
        const FramePlan plan = linearPlan({frame("a.dng", exif), frame("b.dng", exif, other)});
        CHECK(hasProblem(plan, 1, FrameProblemReason::DifferentCamera));
        CHECK(problemOf(plan, 1, FrameProblemReason::DifferentCamera).detail ==
              "frames come from different cameras: b.dng and a.dng");

        // A difference within 1e-4 is the same camera.
        ImageMetadata close = rawMetadata();
        std::get<CameraNative>(close.encoding).daylightScale[2] += 5e-5F;
        CHECK(linearPlan({frame("a.dng", exif), frame("b.dng", exif, close)}).ready());
    }
}

TEST_CASE("A spread over 5 EV fails; a focus stack of two sizes fails", "[tools][frames]") {
    SECTION("Spread") {
        // 1/1000 s against 1/16 s: almost 6 stops.
        const FramePlan wide = linearPlan(
            {frame("a.dng", exposure(1000, 80, 100)), frame("b.dng", exposure(16, 80, 100))});
        CHECK(problemOf(wide, 1, FrameProblemReason::ExposureSpread).detail ==
              "b.dng is 6.0 EV brighter than a.dng; frames may span at most 5 EV");
        CHECK(wide.frameExposure.empty());

        // 1/32 s against 1 s: exactly 5 stops.
        const FramePlan five = linearPlan(
            {frame("a.dng", exposure(32, 80, 100)), frame("b.dng", exposure(1, 80, 100))});
        REQUIRE(five.ready());
        CHECK(five.frameExposure[1] == Approx(-5.0));
    }
    SECTION("Sizes") {
        const ExifInfo exif = exposure(100, 40, 100);
        const ImageMetadata metadata = rawMetadata();
        ImageMetadata larger = metadata;
        larger.size.width += 2;
        const std::vector frames{frame("a.dng", exif, metadata), frame("b.dng", exif, larger)};
        const FramePlan stack =
            planFrames(FrameMode::Linear, ExternalToolKind::FocusStack, frames, 0);
        CHECK(hasProblem(stack, 1, FrameProblemReason::SizeMismatch));
        // A panorama takes frames of any size.
        CHECK(planFrames(FrameMode::Linear, ExternalToolKind::Panorama, frames, 0).ready());

        // Sizes compare upright: a frame stored sideways and turned upright is the same size.
        REQUIRE(metadata.orientation == ImageOrientation::Normal);
        REQUIRE(metadata.size.width != metadata.size.height);
        ImageMetadata sideways = metadata;
        std::swap(sideways.size.width, sideways.size.height);
        sideways.orientation = ImageOrientation::Rotate90;
        CHECK(planFrames(
                  FrameMode::Linear, ExternalToolKind::FocusStack,
                  std::vector{frame("a.dng", exif, metadata), frame("b.dng", exif, sideways)}, 0)
                  .ready());
        ImageMetadata upright = metadata;
        std::swap(upright.size.width, upright.size.height);
        CHECK(hasProblem(
            planFrames(FrameMode::Linear, ExternalToolKind::FocusStack,
                       std::vector{frame("a.dng", exif, metadata), frame("b.dng", exif, upright)},
                       0),
            1, FrameProblemReason::SizeMismatch));
    }
}

TEST_CASE("A panorama frame without lens corrections gives a notice, not a problem",
          "[tools][frames]") {
    const ImageMetadata metadata = rawMetadata();
    const ExifInfo exif = exposure(100, 40, 100);
    const ImageMetadata png = readImageMetadata(test::fixture("testcard-61x41-srgb8.png"));
    const std::vector frames{ToolFrameInput{.photo = Photo("a.dng", metadata, corrected(metadata),
                                                           defaultStateFor(metadata.encoding)),
                                            .exif = exif},
                             frame("b.dng", exif, metadata)};
    const std::string notice =
        "no lens corrections on b.dng: a panorama may show seams; turn them on or accept it";

    for (const FrameMode mode : {FrameMode::ApplySettings, FrameMode::Linear}) {
        const FramePlan plan = planFrames(mode, ExternalToolKind::Panorama, frames, 0);
        CHECK(plan.ready());
        CHECK(plan.warnings == std::vector{notice});
    }
    // A JPEG, PNG or TIFF has no lens corrections to turn on.
    std::vector withPicture = frames;
    withPicture.push_back(frame("c.png", exif, png));
    CHECK(
        planFrames(FrameMode::ApplySettings, ExternalToolKind::Panorama, withPicture, 0).warnings ==
        std::vector{notice});

    // Frames of a focus stack share their vignetting; ignore settings and original cannot turn the
    // corrections on.
    for (const FrameMode mode : {FrameMode::ApplySettings, FrameMode::Linear}) {
        CHECK(planFrames(mode, ExternalToolKind::FocusStack, frames, 0).warnings.empty());
        CHECK(planFrames(mode, ExternalToolKind::Custom, frames, 0).warnings.empty());
    }
    for (const FrameMode mode : {FrameMode::IgnoreSettings, FrameMode::Original}) {
        CHECK(planFrames(mode, ExternalToolKind::Panorama, frames, 0).warnings.empty());
    }
}

TEST_CASE("A linear frame keeps its own noise reduction, lens corrections and demosaic",
          "[tools][frames]") {
    const ImageMetadata metadata = rawMetadata();
    NegativeSettings negative;
    negative.demosaic = Demosaic::Dcb;
    negative.lens.vignettingAmount = 60.0F;
    negative.lens.distortion = true;
    DevelopState state = defaultStateFor(metadata.encoding);
    state.settings.noiseReduction.luminance = 30.0F;
    state.settings.noiseReduction.color = 12.0F;
    state.settings.tone.contrast = 40.0F;
    const Photo own("b.dng", metadata, negative, state);

    const std::vector frames{frame("a.dng", exposure(100, 40, 100)),
                             ToolFrameInput{.photo = own, .exif = exposure(50, 40, 100)}};
    const FramePlan plan = linearPlan(frames);
    REQUIRE(plan.ready());

    const Photo handed = toolFrame(own, plan);
    // resetState resets the develop state only and keeps the negative, so what shows that the frame
    // was reset is the state: its contrast is gone while its negative and noise reduction stay.
    CHECK(handed.state().settings.tone.contrast != state.settings.tone.contrast);
    CHECK(handed.negative() == negative);
    CHECK(handed.state().settings.noiseReduction == state.settings.noiseReduction);
    CHECK(handed.path() == own.path());
}

TEST_CASE("Every linear frame takes the reference's white balance; As Shot becomes its "
          "temperature",
          "[tools][frames]") {
    const ImageMetadata metadata = rawMetadata("linear-32x24-warmwb.dng");
    const CameraNative& camera = cameraOf(metadata);
    const ExifInfo exif = exposure(100, 40, 100);

    DevelopState cool = defaultStateFor(metadata.encoding);
    cool.settings.color.whiteBalance = WhiteBalanceMode::Custom;
    cool.settings.color.temperature = 7500.0F;
    cool.settings.color.tint = 20.0F;
    const Photo other("b.dng", metadata, cool);

    SECTION("An As Shot reference") {
        const std::vector frames{frame("a.dng", exif, metadata),
                                 ToolFrameInput{.photo = other, .exif = exif}};
        const FramePlan plan = linearPlan(frames, 0);
        REQUIRE(plan.ready());
        // As Shot is the light the decode applied, as rendering resolves it.
        const ColourTemperature applied = temperatureForGains(camera, camera.appliedMultipliers);
        CHECK(plan.whiteBalance.kelvin == Approx(applied.kelvin).epsilon(1e-4));
        CHECK(plan.whiteBalance.tint == Approx(applied.tint).margin(1e-3));

        // So the reference itself, rendered at that light as Custom, keeps its colour.
        const ColorSettings own = toolFrame(frames[0].photo, plan).state().settings.color;
        REQUIRE(own.whiteBalance == WhiteBalanceMode::Custom);
        for (const float gain : whiteBalanceDelta(camera, own)) {
            CHECK(gain == Approx(1.0F).margin(1e-3));
        }

        const ColorSettings color = toolFrame(other, plan).state().settings.color;
        CHECK(color.whiteBalance == WhiteBalanceMode::Custom);
        CHECK(color.temperature == plan.whiteBalance.kelvin);
        CHECK(color.tint == plan.whiteBalance.tint);
    }
    SECTION("A Custom reference") {
        const std::vector frames{frame("a.dng", exif, metadata),
                                 ToolFrameInput{.photo = other, .exif = exif}};
        const FramePlan plan = linearPlan(frames, 1);
        REQUIRE(plan.ready());
        CHECK(plan.whiteBalance == ColourTemperature{7500.0F, 20.0F});
        const ColorSettings color = toolFrame(frames[0].photo, plan).state().settings.color;
        CHECK(color.whiteBalance == WhiteBalanceMode::Custom);
        CHECK(color.temperature == 7500.0F);
        CHECK(color.tint == 20.0F);
    }
    SECTION("A Custom reference that names only the tint keeps the applied temperature") {
        DevelopState tinted = defaultStateFor(metadata.encoding);
        tinted.settings.color.whiteBalance = WhiteBalanceMode::Custom;
        tinted.settings.color.tint = -10.0F;
        const std::vector frames{frame("a.dng", exif, metadata, tinted)};
        const FramePlan plan = planFrames(FrameMode::Linear, ExternalToolKind::Custom, frames, 0);
        REQUIRE(plan.ready());
        const ColourTemperature applied = temperatureForGains(camera, camera.appliedMultipliers);
        CHECK(plan.whiteBalance.kelvin == Approx(applied.kelvin).epsilon(1e-4));
        CHECK(plan.whiteBalance.tint == -10.0F);
    }
}

TEST_CASE("Tone, crop, spots, masks and the frame's own Exposure are dropped from a linear frame",
          "[tools][frames]") {
    const ImageMetadata metadata = rawMetadata();
    DevelopState state = test::stateWithMasks();
    const DevelopState spotted = test::stateWithSpots();
    state.spots = spotted.spots;
    state.nextSpotId = spotted.nextSpotId;
    state.settings.tone.exposure = 2.0F;
    state.settings.tone.contrast = 40.0F;
    state.settings.presence.clarity = 30.0F;
    state.settings.color.saturation = -20.0F;
    state.settings.geometry.rotation = QuarterTurn::Clockwise90;
    state.settings.geometry.straighten = 3.0;
    state.settings.geometry.flipHorizontal = true;
    state.settings.effects.vignette.amount = -30.0F;
    const Photo edited("b.dng", metadata, state);

    const std::vector frames{frame("a.dng", exposure(100, 40, 100)),
                             ToolFrameInput{.photo = edited, .exif = exposure(50, 40, 100)}};
    const FramePlan plan = linearPlan(frames);
    REQUIRE(plan.ready());
    const DevelopState handed = toolFrame(edited, plan).state();

    CHECK(handed.spots.empty());
    CHECK(handed.localAdjustments.empty());
    CHECK(handed.settings.tone.exposure == Approx(-1.0));

    // Everything else is the default of a RAW: the reset, then the white balance and Exposure.
    DevelopSettings expected = defaultStateFor(metadata.encoding).settings;
    expected.noiseReduction = state.settings.noiseReduction;
    expected.color.whiteBalance = WhiteBalanceMode::Custom;
    expected.color.temperature = plan.whiteBalance.kelvin;
    expected.color.tint = plan.whiteBalance.tint;
    expected.tone.exposure = handed.settings.tone.exposure;
    CHECK(handed.settings == expected);
}

TEST_CASE("ignore-settings reads no sidecar and ignores the open shot's document; apply-settings "
          "uses the active state; neither filters by marks",
          "[tools][frames]") {
    const test::TempDir directory;
    const fs::path photo = directory.file("frame.dng");
    fs::copy_file(test::fixture("linear-32x24-neutral.dng"), photo);
    {
        // Saved: a snapshot at -1, then the current recipe at +1, rejected.
        EditSession session(openDocument(photo));
        session.setState(exposed(-1.0F));
        session.createSnapshot("Dark");
        session.setState(exposed(1.0F));
        session.save();
    }
    writeSidecarMarks(photo, PhotoMarks{.rating = rejectedRating});
    // The open shot, with unsaved edits.
    OpenDocument open = openDocument(photo);
    open.photo = open.photo.with(exposed(2.0F));
    const ImageMetadata metadata = readImageMetadata(photo);

    SECTION("ignore-settings") {
        for (const std::optional<OpenDocument>& document :
             {std::optional<OpenDocument>{}, std::optional{open}}) {
            const ToolFrameInput bare = openFrame(FrameMode::IgnoreSettings, photo, document);
            CHECK(bare.photo.state() == defaultStateFor(metadata.encoding));
            CHECK(bare.photo.negative() == defaultNegativeFor(metadata));
            CHECK(bare.photo.marks() == PhotoMarks{});
            CHECK_FALSE(bare.sidecarUnreadable);
        }
        const ExportSpec spec = frameSpecOf(FrameMode::IgnoreSettings, ExternalTool{});
        CHECK_FALSE(spec.useSidecars);
        CHECK_FALSE(spec.filter.isActive());
        CHECK_FALSE(spec.snapshot.has_value());
    }
    SECTION("ignore-settings opens a JPEG, PNG or TIFF at the identity") {
        const fs::path picture = directory.file("frame.png");
        fs::copy_file(test::fixture("testcard-61x41-srgb8.png"), picture);
        {
            EditSession session(openDocument(picture));
            session.setState(exposed(1.0F));
            session.save();
        }
        const ToolFrameInput bare = openFrame(FrameMode::IgnoreSettings, picture, std::nullopt);
        CHECK(bare.photo.state() == DevelopState{});
        CHECK(bare.photo.state() == defaultStateFor(bare.photo.metadata().encoding));
    }
    SECTION("linear uses the active state or the open shot's document and reads the EXIF") {
        const ToolFrameInput saved = openFrame(FrameMode::Linear, photo, std::nullopt);
        CHECK(saved.photo.state().settings.tone.exposure == 1.0F);
        const ToolFrameInput unsaved = openFrame(FrameMode::Linear, photo, open);
        CHECK(unsaved.photo.state().settings.tone.exposure == 2.0F);

        // A file that records its capture: the EXIF is read beside the open shot's document.
        const fs::path recorded = directory.file("recorded.dng");
        fs::copy_file(test::fixture("exif-32x24.dng"), recorded);
        OpenDocument shot = openDocument(recorded);
        shot.photo = shot.photo.with(exposed(2.0F));
        const ToolFrameInput withExif = openFrame(FrameMode::Linear, recorded, shot);
        CHECK(withExif.photo.state().settings.tone.exposure == 2.0F);
        REQUIRE(withExif.exif.exposureTime.has_value());
        CHECK(withExif.exif == readExif(recorded));
    }
    SECTION("apply-settings") {
        const ToolFrameInput saved = openFrame(FrameMode::ApplySettings, photo, std::nullopt);
        CHECK(saved.photo.state().settings.tone.exposure == 1.0F);
        const ToolFrameInput unsaved = openFrame(FrameMode::ApplySettings, photo, open);
        CHECK(unsaved.photo.state().settings.tone.exposure == 2.0F);
        // Rendered modes need no EXIF.
        CHECK(saved.exif == ExifInfo{});

        const ExportSpec spec = frameSpecOf(FrameMode::ApplySettings, ExternalTool{});
        CHECK(spec.useSidecars);
        CHECK_FALSE(spec.filter.isActive());
        CHECK_FALSE(spec.snapshot.has_value());
        CHECK(spec.collisions == CollisionPolicy::Refuse);
        CHECK_FALSE(static_cast<bool>(spec.edit));
    }
    SECTION("An unreadable sidecar fails apply-settings and linear, not ignore-settings") {
        const fs::path broken = directory.file("broken.dng");
        fs::copy_file(test::fixture("linear-32x24-neutral.dng"), broken);
        std::ofstream(directory.file("broken.xmp")) << "this is not xml <<<";

        const ToolFrameInput ignored = openFrame(FrameMode::IgnoreSettings, broken, std::nullopt);
        CHECK_FALSE(ignored.sidecarUnreadable);
        CHECK(
            planFrames(FrameMode::IgnoreSettings, ExternalToolKind::Custom, std::vector{ignored}, 0)
                .ready());

        const ToolFrameInput applied = openFrame(FrameMode::ApplySettings, broken, std::nullopt);
        CHECK(applied.sidecarUnreadable);
        const FramePlan plan =
            planFrames(FrameMode::ApplySettings, ExternalToolKind::Custom, std::vector{applied}, 0);
        CHECK(hasProblem(plan, 0, FrameProblemReason::SidecarUnreadable));

        const ToolFrameInput linear = openFrame(FrameMode::Linear, broken, std::nullopt);
        CHECK(linear.sidecarUnreadable);
        CHECK(hasProblem(
            planFrames(FrameMode::Linear, ExternalToolKind::Custom, std::vector{linear}, 0), 0,
            FrameProblemReason::SidecarUnreadable));
    }
}

TEST_CASE("The specs carry the capture group only", "[tools][frames]") {
    const MetadataSelection captureOnly{.capture = true, .location = false, .descriptive = false};
    for (const FrameMode mode :
         {FrameMode::IgnoreSettings, FrameMode::ApplySettings, FrameMode::Linear}) {
        const ExportSpec spec = frameSpecOf(mode, toolOfDepth(32));
        CHECK(spec.metadata == captureOnly);
        CHECK(spec.options.format == ImageFileFormat::Tiff);
    }

    const ExportSpec rendered = frameSpecOf(FrameMode::ApplySettings, toolOfDepth(32));
    CHECK(rendered.options.encoding == NamedEncoding::AdobeRgb);
    CHECK(rendered.options.bitDepth == 16);
    CHECK(rendered.request.rendering != Rendering::LinearCamera);

    const ExportSpec floating = frameSpecOf(FrameMode::Linear, toolOfDepth(32));
    CHECK(floating.request.rendering == Rendering::LinearCamera);
    CHECK(floating.options.bitDepth == 32);
    CHECK(floating.useSidecars);
    CHECK(frameSpecOf(FrameMode::Linear, toolOfDepth(16)).options.bitDepth == 16);

    CHECK_THROWS_AS(frameSpecOf(FrameMode::Original, toolOfDepth(32)), std::invalid_argument);
}

TEST_CASE("A plan refuses no frames or a reference outside them; toolFrame refuses a frame it "
          "does not hold",
          "[tools][frames]") {
    CHECK_THROWS_AS(
        planFrames(FrameMode::Linear, ExternalToolKind::Custom, std::vector<ToolFrameInput>{}, 0),
        std::invalid_argument);
    const std::vector frames{frame("a.dng", exposure(100, 40, 100))};
    CHECK_THROWS_AS(planFrames(FrameMode::Linear, ExternalToolKind::Custom, frames, 1),
                    std::invalid_argument);

    const FramePlan plan = planFrames(FrameMode::Linear, ExternalToolKind::Custom, frames, 0);
    REQUIRE(plan.ready());
    const Photo stranger("z.dng", rawMetadata());
    CHECK_THROWS_AS(toolFrame(stranger, plan), std::invalid_argument);
    // Other modes hand the frame over as it is.
    const FramePlan applied =
        planFrames(FrameMode::ApplySettings, ExternalToolKind::Custom, frames, 0);
    CHECK(toolFrame(stranger.with(exposed(1.0F)), applied).state() == exposed(1.0F));
}
