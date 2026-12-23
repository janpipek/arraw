#include "LinearTiff.h"
#include "ProcessingPlan.h"
#include "SampleConversion.h"
#include "TiffSupport.h"
#include "support/FakeRenderDevice.h"
#include "support/Fixtures.h"
#include "support/LocalAdjustmentStates.h"
#include "support/SpotStates.h"
#include "support/TempDir.h"

#include <BaseLooks.h>
#include <Develop.h>
#include <DevelopState.h>
#include <EditSession.h>
#include <ExifInfo.h>
#include <ExportBatch.h>
#include <ExternalToolRun.h>
#include <ExternalTools.h>
#include <ImageBuffer.h>
#include <ImageExport.h>
#include <ImageImport.h>
#include <NegativeSettings.h>
#include <Photo.h>
#include <PhotoMarks.h>
#include <Sidecar.h>
#include <Snapshots.h>
#include <ToneSettings.h>
#include <WhiteBalance.h>
#include <tiffio.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <exiv2/exiv2.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#ifndef _WIN32
#include <unistd.h>
#endif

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

namespace {

#ifndef ARRAW_FAKE_TOOL
#error "ARRAW_FAKE_TOOL must name the arraw-fake-tool executable; see tests/CMakeLists.txt"
#endif

/// @brief A custom tool that merges by taking the first frame, in every mode but linear.
ExternalTool fakeMerge(std::string extension = "tif") {
    ExternalTool tool;
    tool.name = "Fake merge";
    tool.kind = ExternalToolKind::Custom;
    tool.steps = {ToolStep{{ARRAW_FAKE_TOOL, "merge", "{output}", "{first}"}}};
    tool.resultSuffix = "-merged";
    tool.resultExtension = std::move(extension);
    tool.defaultMode = FrameMode::ApplySettings;
    tool.modes = {FrameMode::Original, FrameMode::IgnoreSettings, FrameMode::ApplySettings};
    return tool;
}

/// @brief A job over some frames that keeps its working folder under @p root.
ExternalToolJob jobOf(const ExternalTool& tool, std::vector<fs::path> frames, FrameMode mode,
                      const fs::path& root) {
    ExternalToolJob job;
    job.tool = tool;
    job.mode = mode;
    job.frames = std::move(frames);
    job.workRoot = root;
    job.keepWorkdir = true;
    return job;
}

/// @brief Copies a RAW fixture to a folder.
fs::path shotIn(const test::TempDir& directory, const char* name,
                const char* fixture = "linear-32x24-neutral.dng") {
    const fs::path path = directory.file(name);
    fs::copy_file(test::fixture(fixture), path);
    return path;
}

/// @brief Saves a shot's exposure into its sidecar.
void saveExposure(const fs::path& shot, float exposure) {
    EditSession session(openDocument(shot));
    session.setState(exposed(exposure));
    session.save();
}

/// @brief Mean of the samples of a file, as loaded.
double meanOf(const fs::path& file) {
    const ImageBuffer image = loadImage(file);
    double sum = 0.0;
    std::size_t count = 0;
    const auto add = [&](auto samples) {
        for (const auto sample : samples) {
            sum += static_cast<double>(sample);
        }
        count = samples.size();
    };
    switch (image.format()) {
    case PixelFormat::RgbU16:
    case PixelFormat::RgbaU16:
        add(image.samples<std::uint16_t>());
        break;
    default:
        add(image.samples<float>());
        break;
    }
    return sum / static_cast<double>(count);
}

/// @brief Lists the entries of a folder by file name.
std::vector<std::string> namesIn(const fs::path& folder) {
    std::vector<std::string> names;
    for (const auto& entry : fs::directory_iterator(folder)) {
        names.push_back(entry.path().filename().string());
    }
    std::ranges::sort(names);
    return names;
}

/// @brief Whether the folder holds no working folder.
bool noWorkdirIn(const fs::path& root) {
    return std::ranges::none_of(
        namesIn(root), [](const std::string& name) { return name.starts_with("arraw-tool-"); });
}

} // namespace

TEST_CASE("apply-settings hands over 16-bit Adobe RGB TIFFs developed with each shot's settings",
          "[tools][run]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path bright = shotIn(directory, "a.dng");
    const fs::path plain = shotIn(directory, "b.dng");
    saveExposure(bright, 1.5F);

    const ExternalToolResult run =
        runExternalTool(jobOf(fakeMerge(), {bright, plain}, FrameMode::ApplySettings, root.path()));
    REQUIRE(run.succeeded());
    REQUIRE(run.frames.size() == 2);
    CHECK(run.frames[0].status == ExportStatus::Written);
    const fs::path first = run.workdir / "frame-001.tif";
    const fs::path second = run.workdir / "frame-002.tif";
    const ImageMetadata written = readImageMetadata(first);
    CHECK(written.size == (ImageSize{32, 24}));
    // Sixteen bits a sample: at least 32 x 24 x 3 x 2 bytes of pixels.
    CHECK(fs::file_size(first) >= 32U * 24U * 6U);
    CHECK(run.frames[0].destination == first);
    CHECK(meanOf(first) > meanOf(second));
    CHECK(fs::exists(run.workdir / "tool.log"));
    CHECK(run.log == run.workdir / "tool.log");
}

TEST_CASE("ignore-settings hands over the shots at their defaults, even the open shot with unsaved "
          "edits",
          "[tools][run]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path edited = shotIn(directory, "a.dng");
    const fs::path plain = shotIn(directory, "b.dng");
    saveExposure(edited, 2.0F);
    OpenDocument open = openDocument(edited);
    open.photo = open.photo.with(exposed(-2.0F));

    ExternalToolJob job =
        jobOf(fakeMerge(), {edited, plain}, FrameMode::IgnoreSettings, root.path());
    job.document = open;
    const ExternalToolResult run = runExternalTool(job);
    REQUIRE(run.succeeded());
    CHECK(meanOf(run.workdir / "frame-001.tif") == Approx(meanOf(run.workdir / "frame-002.tif")));

    // Apply settings, in contrast, takes the open shot's unsaved edits, not the saved ones.
    job.mode = FrameMode::ApplySettings;
    const ExternalToolResult applied = runExternalTool(job);
    REQUIRE(applied.succeeded());
    CHECK(meanOf(applied.workdir / "frame-001.tif") < meanOf(applied.workdir / "frame-002.tif"));
}

TEST_CASE("original hands over copies of the files, and the sources are untouched",
          "[tools][run]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    const fs::path b = shotIn(directory, "b.dng", "bayer-32x24.dng");
    const auto sizeA = fs::file_size(a);
    const auto timeA = fs::last_write_time(a);
    REQUIRE(namesIn(directory.path()).size() == 2);

    const ExternalToolResult run =
        runExternalTool(jobOf(fakeMerge("dng"), {a, b}, FrameMode::Original, root.path()));
    REQUIRE(run.succeeded());
    CHECK(run.frames.empty());
    CHECK(fs::file_size(run.workdir / "frame-001.dng") == sizeA);
    CHECK(fs::file_size(run.workdir / "frame-002.dng") == fs::file_size(b));
    CHECK(fs::file_size(a) == sizeA);
    CHECK(fs::last_write_time(a) == timeA);
    // The result and its sidecar are the only new files beside the sources.
    CHECK(namesIn(directory.path()) ==
          std::vector<std::string>{"a-merged.dng", "a-merged.xmp", "a.dng", "b.dng"});
}

TEST_CASE("A run runs the steps in order and places the result beside the first source",
          "[tools][run]") {
    const test::TempDir directory;
    const test::TempDir elsewhere;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "first.dng");
    const fs::path b = shotIn(elsewhere, "second.dng");

    ExternalTool tool = fakeMerge();
    tool.steps = {ToolStep{{ARRAW_FAKE_TOOL, "args", "order.txt", "one"}},
                  ToolStep{{ARRAW_FAKE_TOOL, "args", "order2.txt", "{inputs}"}},
                  ToolStep{{ARRAW_FAKE_TOOL, "merge", "{output}", "{first}"}}};
    ExternalToolJob job = jobOf(tool, {a, b}, FrameMode::ApplySettings, root.path());
    const ExternalToolResult run = runExternalTool(job);
    REQUIRE(run.succeeded());
    CHECK(run.result == directory.file("first-merged.tif"));
    CHECK(fs::exists(run.result));
    CHECK_FALSE(fs::exists(run.workdir / "result.tif"));

    std::ifstream in(run.workdir / "order2.txt");
    std::string line1;
    std::string line2;
    std::getline(in, line1);
    std::getline(in, line2);
    CHECK(line1 == "frame-001.tif");
    CHECK(line2 == "frame-002.tif");
    std::ifstream log(run.workdir / "tool.log");
    const std::string text(std::istreambuf_iterator<char>(log), {});
    CHECK(text.find("order.txt") < text.find("order2.txt"));
    CHECK(text.find("order2.txt") < text.find("result.tif"));

    // A second run does not replace the first result.
    const ExternalToolResult again = runExternalTool(job);
    REQUIRE(again.succeeded());
    CHECK(again.result == directory.file("first-merged_2.tif"));
}

TEST_CASE("A repeated frame is refused before anything is written", "[tools][run]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    CHECK_THROWS_AS(
        runExternalTool(jobOf(fakeMerge(), {a, a}, FrameMode::ApplySettings, root.path())),
        std::invalid_argument);
    // The same file under another spelling.
    CHECK_THROWS_AS(runExternalTool(jobOf(fakeMerge(), {a, directory.path() / "." / "a.dng"},
                                          FrameMode::ApplySettings, root.path())),
                    std::invalid_argument);
    CHECK(namesIn(root.path()).empty());
    CHECK(namesIn(directory.path()) == std::vector<std::string>{"a.dng"});

    // Other refusals: a mode the tool does not take, too few frames.
    const fs::path b = shotIn(directory, "b.dng");
    CHECK_THROWS_AS(runExternalTool(jobOf(fakeMerge(), {a, b}, FrameMode::Linear, root.path())),
                    std::invalid_argument);
    ExternalTool pair = fakeMerge();
    pair.kind = ExternalToolKind::Panorama;
    CHECK_THROWS_AS(runExternalTool(jobOf(pair, {a}, FrameMode::ApplySettings, root.path())),
                    std::invalid_argument);
}

TEST_CASE("A shortage of free space fails before any frame, saying how much and where",
          "[tools][run]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    const fs::path b = shotIn(directory, "b.dng");
    ExternalToolJob job = jobOf(fakeMerge(), {a, b}, FrameMode::ApplySettings, root.path());
    std::vector<fs::path> asked;
    job.freeSpace = [&](const fs::path& folder) {
        asked.push_back(folder);
        return std::uintmax_t{100};
    };
    const ExternalToolResult run = runExternalTool(job);
    CHECK_FALSE(run.succeeded());
    CHECK(run.frames.empty());
    CHECK(run.error.find("not enough free space") != std::string::npos);
    CHECK(run.error.find(root.path().string()) != std::string::npos);
    CHECK(run.error.find("MB needed") != std::string::npos);
    CHECK(noWorkdirIn(root.path()));
    CHECK(namesIn(directory.path()) == std::vector<std::string>{"a.dng", "b.dng"});
    // The working root fails first, so the destination is not asked about.
    CHECK(asked == std::vector<fs::path>{root.path()});

    // The estimate for 2 shots of 32 x 24 at 6 bytes, twice over, needs 9216 bytes: one
    // megabyte is enough.
    asked.clear();
    job.freeSpace = [&](const fs::path& folder) {
        asked.push_back(folder);
        return std::uintmax_t{1} << 20;
    };
    CHECK(runExternalTool(job).succeeded());
    // The working root, then the first source's folder.
    CHECK(asked == std::vector<fs::path>{root.path(), directory.path()});
}

TEST_CASE("The working folder's space needed is 4, 3 or 2 times the frames by tool kind",
          "[tools][run]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    const fs::path b = shotIn(directory, "b.dng");
    const std::uintmax_t sum = fs::file_size(a) + fs::file_size(b);
    const std::uintmax_t plenty = std::uintmax_t{1} << 40;
    const auto freeIn = [&](std::uintmax_t inRoot) {
        return [&root, inRoot, plenty](const fs::path& folder) {
            return folder == root.path() ? inRoot : plenty;
        };
    };
    for (const auto& [kind, factor] :
         {std::pair{ExternalToolKind::Panorama, 4}, std::pair{ExternalToolKind::FocusStack, 3},
          std::pair{ExternalToolKind::Custom, 2}}) {
        CAPTURE(factor);
        ExternalTool tool = fakeMerge("dng");
        tool.kind = kind;
        ExternalToolJob job = jobOf(tool, {a, b}, FrameMode::Original, root.path());
        job.keepWorkdir = false;
        job.freeSpace = freeIn(sum * factor - 1);
        const ExternalToolResult short_ = runExternalTool(job);
        CHECK(short_.error.find("not enough free space") != std::string::npos);
        CHECK(noWorkdirIn(root.path()));
        job.freeSpace = freeIn(sum * factor);
        const ExternalToolResult enough = runExternalTool(job);
        CHECK(enough.succeeded());
        fs::remove(enough.result);
        fs::remove(fs::path(enough.result).replace_extension(".xmp"));
    }
}

TEST_CASE("A shortage of space beside the first source fails before any frame, naming that folder",
          "[tools][run]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    const fs::path b = shotIn(directory, "b.dng");
    ExternalToolJob job = jobOf(fakeMerge(), {a, b}, FrameMode::ApplySettings, root.path());
    job.freeSpace = [&](const fs::path& folder) {
        return folder == root.path() ? std::uintmax_t{1} << 40 : std::uintmax_t{100};
    };
    const ExternalToolResult run = runExternalTool(job);
    CHECK_FALSE(run.succeeded());
    CHECK(run.error.find("not enough free space in " + directory.path().string()) !=
          std::string::npos);
    CHECK(run.workdir.empty());
    CHECK(noWorkdirIn(root.path()));
    CHECK(namesIn(directory.path()) == std::vector<std::string>{"a.dng", "b.dng"});
}

TEST_CASE("A failed hand-over keeps the working folder, whatever the job asks", "[tools][run]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    const fs::path b = shotIn(directory, "b.dng");
    // The copy of b cannot read it.
    fs::permissions(b, fs::perms::none, fs::perm_options::replace);
    ExternalToolJob job = jobOf(fakeMerge("dng"), {a, b}, FrameMode::Original, root.path());
    job.keepWorkdir = false;
    const ExternalToolResult run = runExternalTool(job);
    fs::permissions(b, fs::perms::owner_all, fs::perm_options::replace);
    CHECK_FALSE(run.succeeded());
    CHECK(run.error.find("cannot copy") != std::string::npos);
    REQUIRE_FALSE(run.workdir.empty());
    CHECK(fs::is_directory(run.workdir));
    CHECK(run.workdir.parent_path() == root.path());
    CHECK(fs::exists(run.workdir / "frame-001.dng"));
}

TEST_CASE("The device is released before the first tool step", "[tools][run]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    test::FakeDeviceControl control;
    ExternalToolJob job = jobOf(fakeMerge(), {a}, FrameMode::ApplySettings, root.path());
    job.devicePolicy = DevicePolicy{.preference = DevicePreference::Gpu};
    job.deviceFactory = test::fakeDeviceFactory(control);

    int createdAtStep = -1;
    int destroyedAtStep = -1;
    const ExternalToolResult run = runExternalTool(job, [&](const ToolProgress& progress) {
        if (progress.phase == ToolPhase::Running && createdAtStep < 0) {
            createdAtStep = control.created;
            destroyedAtStep = control.destroyed;
        }
    });
    REQUIRE(run.succeeded());
    CHECK(control.created >= 1);
    CHECK(createdAtStep == control.created);
    CHECK(destroyedAtStep == control.created);
}

TEST_CASE("The result's sidecar lists the sources and the tool", "[tools][run]") {
    const test::TempDir directory;
    const test::TempDir other;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    const fs::path b = shotIn(other, "b.dng");
    const ExternalToolResult run =
        runExternalTool(jobOf(fakeMerge(), {a, b}, FrameMode::ApplySettings, root.path()));
    REQUIRE(run.succeeded());
    const auto contents = readSidecar(run.result);
    REQUIRE(contents.has_value());
    REQUIRE(contents->provenance.has_value());
    CHECK(contents->provenance->tool == "Fake merge");
    REQUIRE(contents->provenance->sources.size() == 2);
    CHECK(contents->provenance->sources[0] == fs::path("a.dng"));
    CHECK(fs::weakly_canonical(run.result.parent_path() / contents->provenance->sources[1]) ==
          fs::weakly_canonical(b));
    CHECK(run.warnings.empty());
}

TEST_CASE("A failing step stops the run, keeps the working folder and names the step and the log",
          "[tools][run]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    ExternalToolJob job = jobOf(fakeMerge(), {a}, FrameMode::ApplySettings, root.path());
    job.keepWorkdir = false;
    job.tool.steps = {ToolStep{{ARRAW_FAKE_TOOL, "args", "one.txt", "x"}},
                      ToolStep{{ARRAW_FAKE_TOOL, "fail", "3", "2"}},
                      ToolStep{{ARRAW_FAKE_TOOL, "args", "three.txt", "{output}"}}};
    const ExternalToolResult run = runExternalTool(job);
    CHECK_FALSE(run.succeeded());
    CHECK(run.failedStep == std::optional<std::size_t>{1});
    CHECK(run.error.find("step 2") != std::string::npos);
    CHECK(run.error.find("failing with code 3") != std::string::npos);
    CHECK(run.error.find((run.workdir / "tool.log").string()) != std::string::npos);
    // The job did not ask to keep the folder; a failure keeps it all the same.
    REQUIRE_FALSE(job.keepWorkdir);
    REQUIRE_FALSE(run.workdir.empty());
    CHECK(fs::exists(run.workdir / "one.txt"));
    CHECK_FALSE(fs::exists(run.workdir / "three.txt"));
    CHECK(fs::exists(run.log));
    CHECK(namesIn(directory.path()) == std::vector<std::string>{"a.dng"});
}

TEST_CASE("A missing {output} is a failure", "[tools][run]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    ExternalToolJob job = jobOf(fakeMerge(), {a}, FrameMode::ApplySettings, root.path());
    job.keepWorkdir = false;
    job.tool.steps = {ToolStep{{ARRAW_FAKE_TOOL, "args", "other.txt", "{output}"}}};
    const ExternalToolResult run = runExternalTool(job);
    CHECK_FALSE(run.succeeded());
    CHECK(run.error.find("result.tif") != std::string::npos);
    CHECK(fs::exists(run.workdir));
    CHECK(namesIn(directory.path()) == std::vector<std::string>{"a.dng"});
}

TEST_CASE("An unreadable sidecar fails its frame and the run, before any step", "[tools][run]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    const fs::path b = shotIn(directory, "b.dng");
    std::ofstream(directory.file("b.xmp")) << "this is not xml <<<";
    ExternalToolJob job = jobOf(fakeMerge(), {a, b}, FrameMode::ApplySettings, root.path());
    const ExternalToolResult run = runExternalTool(job);
    CHECK_FALSE(run.succeeded());
    REQUIRE(run.problems.size() == 1);
    CHECK(run.problems[0].frame == 1);
    CHECK(run.problems[0].reason == FrameProblemReason::SidecarUnreadable);
    CHECK(run.error.find("b.dng") != std::string::npos);
    CHECK(noWorkdirIn(root.path()));

    // Ignore settings reads no sidecar, so the same frames go.
    job.mode = FrameMode::IgnoreSettings;
    CHECK(runExternalTool(job).succeeded());
}

TEST_CASE("A preflight failure writes nothing", "[tools][run]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    const fs::path b = shotIn(directory, "b.dng");
    std::ofstream(directory.file("a.xmp")) << "not xml <<<";
    const auto before = namesIn(directory.path());

    SECTION("an unreadable sidecar") {
        const ExternalToolResult run =
            runExternalTool(jobOf(fakeMerge(), {a, b}, FrameMode::ApplySettings, root.path()));
        CHECK_FALSE(run.succeeded());
    }
    SECTION("a program that was not found") {
        ExternalToolJob job = jobOf(fakeMerge(), {b}, FrameMode::ApplySettings, root.path());
        job.programs = {ProgramLocation{.program = "no-such-program", .path = {}}};
        const ExternalToolResult run = runExternalTool(job);
        CHECK_FALSE(run.succeeded());
        CHECK(run.error.find("no-such-program") != std::string::npos);
    }
    SECTION("a missing file") {
        const ExternalToolResult run = runExternalTool(jobOf(
            fakeMerge(), {b, directory.file("gone.dng")}, FrameMode::ApplySettings, root.path()));
        CHECK_FALSE(run.succeeded());
    }
    CHECK(namesIn(directory.path()) == before);
    CHECK(namesIn(root.path()).empty());
}

TEST_CASE("Cancelling during a step stops it, leaves no result and deletes the working folder",
          "[tools][run][slow]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    ExternalToolJob job = jobOf(fakeMerge(), {a}, FrameMode::ApplySettings, root.path());
    job.keepWorkdir = false;
    job.tool.steps = {ToolStep{{ARRAW_FAKE_TOOL, "sleep", "30"}},
                      ToolStep{{ARRAW_FAKE_TOOL, "args", "x.txt", "{output}"}}};

    ProgressChannel channel;
    std::jthread canceller;
    const auto began = std::chrono::steady_clock::now();
    const ExternalToolResult run = runExternalTool(
        job,
        [&](const ToolProgress& progress) {
            if (progress.phase == ToolPhase::Running) {
                canceller = std::jthread([&channel] {
                    std::this_thread::sleep_for(std::chrono::milliseconds(300));
                    channel.cancel();
                });
            }
        },
        discardedDiagnostics(), &channel);
    CHECK(std::chrono::steady_clock::now() - began < std::chrono::seconds(20));
    CHECK(run.cancelled);
    CHECK_FALSE(run.succeeded());
    CHECK(run.error.empty());
    CHECK(run.workdir.empty());
    CHECK(noWorkdirIn(root.path()));
    CHECK(namesIn(directory.path()) == std::vector<std::string>{"a.dng"});
}

TEST_CASE("The working folder is deleted after success or cancel unless kept", "[tools][run]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    ExternalToolJob job = jobOf(fakeMerge(), {a}, FrameMode::ApplySettings, root.path());

    SECTION("success, kept") {
        const ExternalToolResult run = runExternalTool(job);
        REQUIRE(run.succeeded());
        CHECK(fs::is_directory(run.workdir));
    }
    SECTION("success, not kept") {
        job.keepWorkdir = false;
        const ExternalToolResult run = runExternalTool(job);
        REQUIRE(run.succeeded());
        CHECK(run.workdir.empty());
        CHECK(run.log.empty());
        CHECK(noWorkdirIn(root.path()));
    }
    SECTION("cancelled, kept or not") {
        ProgressChannel channel;
        const auto cancelAtFirstStep = [&](const ToolProgress& progress) {
            if (progress.phase == ToolPhase::Running) {
                channel.cancel();
            }
        };
        const ExternalToolResult kept =
            runExternalTool(job, cancelAtFirstStep, discardedDiagnostics(), &channel);
        CHECK(kept.cancelled);
        CHECK(fs::is_directory(kept.workdir));
        fs::remove_all(kept.workdir);
        job.keepWorkdir = false;
        ProgressChannel again;
        const ExternalToolResult gone = runExternalTool(
            job,
            [&](const ToolProgress& progress) {
                if (progress.phase == ToolPhase::Running) {
                    again.cancel();
                }
            },
            discardedDiagnostics(), &again);
        CHECK(gone.cancelled);
        CHECK(gone.workdir.empty());
        CHECK(noWorkdirIn(root.path()));
    }
}

TEST_CASE("A working folder that cannot be deleted after a cancel is reported, not thrown",
          "[tools][run]") {
#ifdef _WIN32
    SKIP("deletion is refused through permissions on POSIX only");
#else
    if (geteuid() == 0) {
        SKIP("root deletes read-only folders");
    }
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    ExternalToolJob job = jobOf(fakeMerge(), {a}, FrameMode::ApplySettings, root.path());
    job.keepWorkdir = false;
    ProgressChannel channel;
    fs::path locked;
    const ExternalToolResult run = runExternalTool(
        job,
        [&](const ToolProgress& progress) {
            if (progress.phase != ToolPhase::Running) {
                return;
            }
            for (const std::string& name : namesIn(root.path())) {
                locked = root.path() / name / "stuck";
            }
            fs::create_directory(locked);
            std::ofstream(locked / "file") << "x";
            fs::permissions(locked, fs::perms::owner_read | fs::perms::owner_exec);
            channel.cancel();
        },
        discardedDiagnostics(), &channel);
    fs::permissions(locked, fs::perms::owner_all);
    CHECK(run.cancelled);
    REQUIRE(run.warnings.size() == 1);
    CHECK(run.warnings[0].find("could not be deleted") != std::string::npos);
    CHECK_FALSE(run.workdir.empty());
#endif
}

TEST_CASE("Progress goes through handing over, running and importing in order", "[tools][run]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = shotIn(directory, "a.dng");
    const fs::path b = shotIn(directory, "b.dng");
    ExternalToolJob job = jobOf(fakeMerge(), {a, b}, FrameMode::ApplySettings, root.path());
    job.tool.steps = {ToolStep{{ARRAW_FAKE_TOOL, "args", "x.txt", "x"}},
                      ToolStep{{ARRAW_FAKE_TOOL, "merge", "{output}", "{first}"}}};
    std::vector<ToolProgress> seen;
    const ExternalToolResult run =
        runExternalTool(job, [&](const ToolProgress& progress) { seen.push_back(progress); });
    REQUIRE(run.succeeded());
    REQUIRE_FALSE(seen.empty());

    CHECK(seen.front().phase == ToolPhase::HandingOver);
    CHECK(seen.back().phase == ToolPhase::Importing);
    CHECK(seen.back().fraction == 1.0);
    CHECK(std::ranges::is_sorted(seen, {}, [](const ToolProgress& p) { return p.phase; }));
    for (const ToolProgress& progress : seen) {
        CHECK(progress.fraction >= 0.0);
        CHECK(progress.fraction <= 1.0);
        if (progress.phase == ToolPhase::HandingOver) {
            CHECK(progress.count == 2);
            CHECK(progress.index < 2);
            CHECK((progress.label == "a.dng" || progress.label == "b.dng"));
        }
    }
    std::vector<std::size_t> steps;
    for (const ToolProgress& progress : seen) {
        if (progress.phase == ToolPhase::Running) {
            CHECK(progress.count == 2);
            steps.push_back(progress.index);
        }
    }
    CHECK(steps == std::vector<std::size_t>{0, 1});
}

namespace {

/// @brief A custom tool that merges linear frames by taking the first.
ExternalTool fakeLinearMerge(int depth = 32) {
    ExternalTool tool = fakeMerge();
    tool.modes = {FrameMode::Linear};
    tool.defaultMode = FrameMode::Linear;
    tool.linearDepth = depth;
    return tool;
}

/// @brief Changes what a file's EXIF records.
void editExif(const fs::path& file, const std::function<void(Exiv2::ExifData&)>& change) {
    auto image = Exiv2::ImageFactory::open(file.string());
    image->readMetadata();
    change(image->exifData());
    image->writeMetadata();
}

/// @brief Copies `exif-32x24.dng` (f/2.8, ISO 400, 35 mm, a neutral ramp) to a folder, with a
/// shutter time of 1/@p perSecond s.
fs::path exposedShot(const test::TempDir& directory, const char* name, std::uint32_t perSecond) {
    const fs::path path = shotIn(directory, name, "exif-32x24.dng");
    editExif(path, [&](Exiv2::ExifData& exif) {
        exif["Exif.Photo.ExposureTime"] = Exiv2::URational(1, perSecond);
    });
    return path;
}

/// @brief What a generated RAW holds.
struct ShotPixels {
    /// @brief Camera value of every pixel, white balance applied.
    float level = 0.2F;

    /// @brief Shutter time, as 1/perSecond s.
    std::uint32_t perSecond = 100;

    /// @brief Multipliers the camera applied, green 1.
    Gains whiteBalance{1.0F, 1.0F, 1.0F};

    /// @brief Whether the left quarter is blown in every channel.
    bool blown = false;
};

/// @brief Writes a flat RAW of the camera of `exif-32x24.dng`, with its EXIF (f/2.8, ISO 400)
/// and a shutter time of its own.
fs::path generatedShot(const test::TempDir& directory, const char* name, const ShotPixels& shot) {
    CameraNative camera = cameraOf(rawMetadata("exif-32x24.dng"));
    camera.asShotMultipliers = shot.whiteBalance;
    camera.appliedMultipliers = shot.whiteBalance;
    ImageBuffer image({32, 24}, PixelFormat::RgbaF32, camera);
    auto samples = image.samples<float>();
    for (std::size_t at = 0; at < samples.size(); at += 4) {
        const float value = shot.blown && (at / 4) % 32 < 8 ? 1.0F : shot.level;
        samples[at] = value;
        samples[at + 1] = value;
        samples[at + 2] = value;
        samples[at + 3] = 1.0F;
    }
    ExportMetadata metadata;
    metadata.source = test::fixture("exif-32x24.dng");
    metadata.overrides.exposureTime = URational{1, shot.perSecond};
    const fs::path path = directory.file(name);
    exportImage(image, path, {.format = ImageFileFormat::Dng, .bitDepth = 16}, metadata);
    return path;
}

/// @brief Saves a shot's settings with no noise reduction, so that nothing blends its pixels.
void saveWithoutNoiseReduction(const fs::path& shot) {
    const Photo photo = openPhoto(shot);
    DevelopState state = photo.state();
    state.settings.noiseReduction = {};
    writeSidecar(photo.with(std::move(state)));
}

/// @brief Reads one pixel's colour as a fraction of full scale.
std::array<float, 3> colourAt(const ImageBuffer& image, std::uint32_t x, std::uint32_t y) {
    const ImageBuffer pixels = toRgbaF32(image);
    const auto samples = pixels.samples<float>();
    const std::size_t at = (static_cast<std::size_t>(y) * image.size().width + x) * 4;
    return {samples[at], samples[at + 1], samples[at + 2]};
}

/// @brief Checks that a colour is another within a tolerance, channel by channel.
void checkColour(const std::array<float, 3>& actual, const std::array<float, 3>& expected,
                 float tolerance) {
    for (std::size_t c = 0; c < 3; ++c) {
        CAPTURE(c, actual[c], expected[c]);
        CHECK(std::abs(actual[c] - expected[c]) <= tolerance);
    }
}

} // namespace

TEST_CASE("Linear frames are camera-space TIFFs at the darkest frame's exposure, with its EXIF "
          "exposure",
          "[tools][run][linear]") {
    const test::TempDir directory;
    const fs::path dark = exposedShot(directory, "a.dng", 100);
    const fs::path bright = exposedShot(directory, "b.dng", 50);
    // The bright frame's file gives no 35 mm focal length; the lens recorded for it does.
    editExif(bright, [](Exiv2::ExifData& exif) {
        exif.erase(exif.findKey(Exiv2::ExifKey("Exif.Photo.FocalLengthIn35mmFilm")));
    });
    {
        const Photo photo = openPhoto(bright);
        NegativeSettings negative = photo.negative();
        RecordedLens lens;
        lens.maker = "Arraw";
        lens.model = "Fixture";
        lens.cropFactor = 1.6;
        negative.lens.lens = lens;
        writeSidecar(photo.with(std::move(negative)));
    }
    const CameraNative camera = cameraOf(readImageMetadata(dark));
    const ImageBuffer decoded = loadImage(dark);

    for (const int depth : {32, 16}) {
        CAPTURE(depth);
        const test::TempDir root;
        const ExternalToolResult run = runExternalTool(
            jobOf(fakeLinearMerge(depth), {dark, bright}, FrameMode::Linear, root.path()));
        REQUIRE(run.succeeded());
        const fs::path first = run.workdir / "frame-001.tif";
        const fs::path second = run.workdir / "frame-002.tif";
        {
            const auto tiff = tiffsupport::TiffHandle::readFile(first);
            std::uint16_t bits = 0;
            REQUIRE(TIFFGetField(tiff.get(), TIFFTAG_BITSPERSAMPLE, &bits) != 0);
            CHECK(bits == depth);
        }

        // The darkest frame is its camera's values as decoded; the other, a stop brighter at
        // capture, is brought a stop down to it.
        const ImageBuffer a = readLinearTiff(first, camera);
        const ImageBuffer b = readLinearTiff(second, camera);
        for (const std::uint32_t x : {0U, 8U, 16U, 24U, 31U}) {
            CAPTURE(x);
            const std::array<float, 3> source = colourAt(decoded, x, 12);
            checkColour(colourAt(a, x, 12), source, 2e-3F);
            checkColour(colourAt(b, x, 12), {source[0] / 2, source[1] / 2, source[2] / 2}, 2e-3F);
        }

        for (const fs::path& frame : {first, second}) {
            CAPTURE(frame);
            const ExifInfo exif = readExif(frame);
            CHECK(exif.exposureTime == URational{1, 100});
            CHECK(exif.fNumber == URational{28, 10});
            CHECK(exif.photographicSensitivity == 400U);
        }
        CHECK(readExif(first).focalLengthIn35mmFilm == 52);
        CHECK(readExif(second).focalLengthIn35mmFilm == 56);
    }
}

TEST_CASE("A linear run returns a DNG that arraw opens with the reference's camera and white "
          "balance",
          "[tools][run][linear]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path neutral = generatedShot(directory, "a.dng", {.level = 0.2F});
    const fs::path warm =
        generatedShot(directory, "b.dng", {.level = 0.2F, .whiteBalance = {2.0F, 1.0F, 1.25F}});

    ExternalToolJob job = jobOf(fakeLinearMerge(), {neutral, warm}, FrameMode::Linear, root.path());
    job.reference = 1;
    const ExternalToolResult run = runExternalTool(job);
    REQUIRE(run.succeeded());
    CHECK(run.result == directory.file("a-merged.dng"));
    CHECK(fs::exists(directory.file("a-merged.xmp")));

    const ImageMetadata result = readImageMetadata(run.result);
    REQUIRE(std::holds_alternative<CameraNative>(result.encoding));
    const CameraNative& camera = cameraOf(result);
    const CameraNative reference = cameraOf(readImageMetadata(warm));
    for (std::size_t i = 0; i < 9; ++i) {
        CAPTURE(i);
        CHECK(std::abs(camera.toWorking.values[i] - reference.toWorking.values[i]) < 1e-4F);
    }
    for (std::size_t c = 0; c < 3; ++c) {
        CAPTURE(c);
        CHECK(std::abs(camera.daylightScale[c] / reference.daylightScale[c] - 1.0F) < 1e-4F);
        CHECK(std::abs(camera.asShotMultipliers[c] - reference.appliedMultipliers[c]) < 1e-3F);
    }
    // The first frame's grey, balanced for the reference's light.
    checkColour(colourAt(loadImage(run.result), 20, 12), {0.4F, 0.2F, 0.25F}, 2e-3F);
}

TEST_CASE("The result's EXIF has the darkest frame's ExposureTime, FNumber and ISO, and the "
          "reference's other capture fields",
          "[tools][run][linear]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path dark = exposedShot(directory, "a.dng", 250);
    const fs::path reference = exposedShot(directory, "b.dng", 125);
    editExif(reference, [](Exiv2::ExifData& exif) {
        exif["Exif.Photo.FNumber"] = Exiv2::URational(40, 10);
        exif["Exif.Photo.ISOSpeedRatings"] = std::uint16_t{1600};
        exif["Exif.Photo.FocalLength"] = Exiv2::URational(50, 1);
        exif["Exif.Photo.DateTimeOriginal"] = std::string("2024:05:02 11:00:00");
    });

    ExternalToolJob job =
        jobOf(fakeLinearMerge(), {dark, reference}, FrameMode::Linear, root.path());
    job.reference = 1;
    const ExternalToolResult run = runExternalTool(job);
    REQUIRE(run.succeeded());

    const ExifInfo exif = readExif(run.result);
    CHECK(exif.exposureTime == URational{1, 250});
    CHECK(exif.fNumber == URational{28, 10});
    CHECK(exif.photographicSensitivity == 400U);
    CHECK(exif.focalLength == URational{50, 1});
    CHECK(exif.dateTimeOriginal == "2024:05:02 11:00:00");
    CHECK(exif.make == "Arraw");
    CHECK(exif.model == "Fixture One");
}

TEST_CASE("A result used as a frame of a second merge is matched by its own EXIF",
          "[tools][run][linear]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = exposedShot(directory, "a.dng", 100);
    const fs::path b = exposedShot(directory, "b.dng", 50);
    const ExternalToolResult first =
        runExternalTool(jobOf(fakeLinearMerge(), {a, b}, FrameMode::Linear, root.path()));
    REQUIRE(first.succeeded());
    CHECK(readExif(first.result).exposureTime == URational{1, 100});

    // Two stops brighter than the result's pixels, not one stop brighter than its reference.
    const fs::path c = exposedShot(directory, "c.dng", 25);
    const std::vector<ToolFrameInput> frames{
        openFrame(FrameMode::Linear, first.result, std::nullopt),
        openFrame(FrameMode::Linear, c, std::nullopt)};
    const FramePlan plan = planFrames(FrameMode::Linear, ExternalToolKind::Custom, frames, 0);
    REQUIRE(plan.ready());
    REQUIRE(plan.frameExposure.size() == 2);
    CHECK(plan.frameExposure[0] == Approx(0.0));
    CHECK(plan.frameExposure[1] == Approx(-2.0));

    const ExternalToolResult second = runExternalTool(
        jobOf(fakeLinearMerge(), {first.result, c}, FrameMode::Linear, root.path()));
    REQUIRE(second.succeeded());
    CHECK(readExif(second.result).exposureTime == URational{1, 100});
}

TEST_CASE("Blown pixels of an auto-white-balanced series reach the result without a cast",
          "[tools][run][linear]") {
    const test::TempDir directory;
    const test::TempDir root;
    // The camera balanced each frame on its own; the reference is the darker, warmer one.
    const fs::path bright =
        generatedShot(directory, "a.dng", {.level = 0.2F, .perSecond = 50, .blown = true});
    const fs::path dark = generatedShot(
        directory, "b.dng", {.level = 0.1F, .perSecond = 100, .whiteBalance = {2.0F, 1.0F, 1.25F}});
    saveWithoutNoiseReduction(bright);
    saveWithoutNoiseReduction(dark);

    ExternalToolJob job = jobOf(fakeLinearMerge(), {bright, dark}, FrameMode::Linear, root.path());
    job.reference = 1;
    const ExternalToolResult run = runExternalTool(job);
    REQUIRE(run.succeeded());

    // A stop down under the reference's light, the blown area would be (1, 0.5, 0.625) if its
    // colour were kept; it is neutral instead, in the frame and in the result.
    const CameraNative camera = cameraOf(readImageMetadata(dark));
    const ImageBuffer frame = readLinearTiff(run.workdir / "frame-001.tif", camera);
    checkColour(colourAt(frame, 3, 12), {1.0F, 1.0F, 1.0F}, 2e-3F);
    const ImageBuffer result = loadImage(run.result);
    checkColour(colourAt(result, 3, 12), {1.0F, 1.0F, 1.0F}, 2e-3F);
    // The rest keeps its colour: the grey of the bright frame a stop down, balanced as the
    // reference.
    checkColour(colourAt(result, 20, 12), {0.2F, 0.1F, 0.125F}, 2e-3F);
}

TEST_CASE("The result opens as bright as the reference: Exposure E_ref plus the headroom, and the "
          "DNG's BaselineExposure the same",
          "[tools][run][linear]") {
    const test::TempDir directory;
    const test::TempDir root;
    // The reference was exposed a stop more than the darkest frame, and its pixels show it.
    const fs::path dark = generatedShot(directory, "a.dng", {.level = 0.1F, .perSecond = 100});
    const fs::path reference = generatedShot(directory, "b.dng", {.level = 0.2F, .perSecond = 50});
    saveExposure(reference, 0.5F);

    ExternalToolJob job =
        jobOf(fakeLinearMerge(), {dark, reference}, FrameMode::Linear, root.path());
    job.reference = 1;
    const ExternalToolResult run = runExternalTool(job);
    REQUIRE(run.succeeded());

    const Photo result = openPhoto(run.result);
    CHECK(result.state().settings.tone.exposure == Approx(1.5F));
    {
        const auto tiff = tiffsupport::TiffHandle::readFile(run.result);
        float baseline = 0.0F;
        REQUIRE(TIFFGetField(tiff.get(), TIFFTAG_BASELINEEXPOSURE, &baseline) != 0);
        CHECK(baseline == Approx(1.5F));
    }

    // The result holds the darkest frame's pixels; developed as it opens, it is as bright as the
    // reference developed with its own settings.
    const Photo shot = openPhoto(reference);
    const ImageBuffer developedResult = develop(loadImage(run.result), result.state(), {});
    const ImageBuffer developedReference = develop(loadImage(reference), shot.state(), {});
    const std::array<float, 3> expected = colourAt(developedReference, 16, 12);
    for (std::size_t c = 0; c < 3; ++c) {
        CAPTURE(c);
        CHECK(colourAt(developedResult, 16, 12)[c] == Approx(expected[c]).epsilon(0.01));
    }
}

TEST_CASE("The result opens with the reference's base look and noise reduction off",
          "[tools][run][linear]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path a = exposedShot(directory, "a.dng", 100);
    const fs::path reference = exposedShot(directory, "b.dng", 100);
    REQUIRE(defaultBaseLook() != linearBaseLook);
    {
        const Photo photo = openPhoto(reference);
        DevelopState state = photo.state();
        state.settings.tone.baseLook = BaseLookId{std::string(linearBaseLook)};
        state.settings.noiseReduction.luminance = 40.0F;
        state.settings.noiseReduction.color = 30.0F;
        state.settings.color.whiteBalance = WhiteBalanceMode::Custom;
        state.settings.color.temperature = 4000.0F;
        state.settings.color.tint = 5.0F;
        state.settings.tone.contrast = 30.0F;
        writeSidecar(photo.with(std::move(state)));
    }

    ExternalToolJob job = jobOf(fakeLinearMerge(), {a, reference}, FrameMode::Linear, root.path());
    job.reference = 1;
    const ExternalToolResult run = runExternalTool(job);
    REQUIRE(run.succeeded());

    const Photo result = openPhoto(run.result);
    const DevelopSettings& settings = result.state().settings;
    CHECK(settings.tone.baseLook.token == linearBaseLook);
    CHECK(settings.noiseReduction == NoiseReductionSettings{});
    // As Shot is the reference's light, through the DNG's neutral; nothing else is carried.
    CHECK(settings.color.whiteBalance == WhiteBalanceMode::AsShot);
    CHECK(settings.tone.contrast == 0.0F);
    CHECK_FALSE(result.negative().lens.any());
}

TEST_CASE("A frame without capture exposure fails the run before any step",
          "[tools][run][linear]") {
    const test::TempDir directory;
    const test::TempDir root;
    const fs::path recorded = exposedShot(directory, "a.dng", 100);
    const fs::path bare = shotIn(directory, "b.dng");
    ExternalTool tool = fakeLinearMerge();
    tool.steps.insert(tool.steps.begin(), ToolStep{{ARRAW_FAKE_TOOL, "args", "ran.txt", "x"}});

    const ExternalToolResult run =
        runExternalTool(jobOf(tool, {recorded, bare}, FrameMode::Linear, root.path()));
    CHECK_FALSE(run.succeeded());
    REQUIRE(run.problems.size() == 1);
    CHECK(run.problems[0].frame == 1);
    CHECK(run.problems[0].reason == FrameProblemReason::MissingCapture);
    CHECK(run.error.find("b.dng") != std::string::npos);
    CHECK(run.workdir.empty());
    CHECK(namesIn(root.path()).empty());
    CHECK(namesIn(directory.path()) == std::vector<std::string>{"a.dng", "b.dng"});
}

TEST_CASE("Transparent result pixels become black", "[tools][run][linear]") {
    const test::TempDir directory;
    const test::TempDir root;
    const test::TempDir tools;
    const fs::path a = exposedShot(directory, "a.dng", 100);
    const fs::path b = exposedShot(directory, "b.dng", 100);

    // What the tool writes: grey, with its left half transparent.
    ImageBuffer written({32, 24}, PixelFormat::RgbaF32, cameraOf(readImageMetadata(a)));
    auto samples = written.samples<float>();
    for (std::size_t at = 0; at < samples.size(); at += 4) {
        samples[at] = 0.3F;
        samples[at + 1] = 0.3F;
        samples[at + 2] = 0.3F;
        samples[at + 3] = (at / 4) % 32 < 16 ? 0.0F : 1.0F;
    }
    const fs::path transparent = tools.file("transparent.tif");
    {
        const QByteArray bytes = writeLinearTiff(written, 32, true);
        std::ofstream out(transparent, std::ios::binary);
        out.write(bytes.constData(), bytes.size());
    }
    ExternalTool tool = fakeLinearMerge();
    tool.steps = {ToolStep{{ARRAW_FAKE_TOOL, "copy", transparent.string(), "{output}"}}};

    const ExternalToolResult run =
        runExternalTool(jobOf(tool, {a, b}, FrameMode::Linear, root.path()));
    REQUIRE(run.succeeded());
    const ImageBuffer result = loadImage(run.result);
    checkColour(colourAt(result, 3, 12), {0.0F, 0.0F, 0.0F}, 1e-4F);
    checkColour(colourAt(result, 24, 12), {0.3F, 0.3F, 0.3F}, 2e-3F);
}
