#include "ProcessingPlan.h"
#include "Resample.h"
#include "SampleConversion.h"
#include "TonePlan.h"
#include "support/Fixtures.h"
#include "support/SpotStates.h"

#include <ColorEncoding.h>
#include <Develop.h>
#include <DevelopSettings.h>
#include <DevelopState.h>
#include <ImageBuffer.h>
#include <ImageImport.h>
#include <LensCorrection.h>
#include <LocalAdjustmentEdits.h>
#include <LocalAdjustments.h>
#include <RenderCheckpoint.h>
#include <RenderDevice.h>
#include <Renderer.h>
#include <Spots.h>
#include <WhiteBalance.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <utility>
#include <variant>
#include <vector>

using namespace arraw;

// Linear camera-space rendering (ADR 064, section 2): what a linear render applies, what it
// leaves out, how it treats blown pixels and what it is tagged. The device's mirror is in
// tests/gpu/test_GpuDevelop.cpp.

namespace {

/// @brief Asks for a linear render, at the photograph's own size unless told otherwise.
RenderRequest linearRequest(RenderRequest request = {}) {
    request.rendering = Rendering::LinearCamera;
    return request;
}

/// @brief Decodes a fixture RAW and scales its values down, keeping its encoding and orientation.
///
/// Every committed ramp reaches the clip level; scaled to at most @p scale, no pixel is in the
/// clip band (from 0.5), so the blend leaves every pixel alone.
ImageBuffer dimmed(const char* name, float scale) {
    ImageBuffer image = toRgbaF32(loadImage(test::fixture(name)));
    const auto samples = image.samples<float>();
    for (std::size_t index = 0; index < samples.size(); index += 4) {
        samples[index] *= scale;
        samples[index + 1] *= scale;
        samples[index + 2] *= scale;
    }
    return image;
}

/// @brief Reads a fixture's camera description.
CameraNative cameraOf(const char* name) {
    return std::get<CameraNative>(loadImage(test::fixture(name)).encoding());
}

/// @brief Builds a one-row image of colours in a camera encoding, opaque.
ImageBuffer rowOf(const CameraNative& camera, const std::vector<Colour>& colours) {
    ImageBuffer image({static_cast<std::uint32_t>(colours.size()), 1}, PixelFormat::RgbaF32,
                      camera);
    const auto samples = image.samples<float>();
    for (std::size_t pixel = 0; pixel < colours.size(); ++pixel) {
        samples[pixel * 4] = colours[pixel][0];
        samples[pixel * 4 + 1] = colours[pixel][1];
        samples[pixel * 4 + 2] = colours[pixel][2];
        samples[pixel * 4 + 3] = 1.0F;
    }
    return image;
}

/// @brief Reads one pixel, alpha included.
std::array<float, 4> pixelOf(const ImageBuffer& image, std::uint32_t x, std::uint32_t y) {
    const auto samples = image.samples<float>();
    const float* pixel = &samples[(static_cast<std::size_t>(y) * image.size().width + x) * 4];
    return {pixel[0], pixel[1], pixel[2], pixel[3]};
}

/// @brief Tells whether two values agree to a relative error, with a floor near zero.
bool close(double expected, double actual, double tolerance) {
    return std::abs(expected - actual) <= tolerance * std::max(std::abs(expected), 1.0);
}

/// @brief Gives the largest difference between two images of the same size, relative to the
/// expected value where it is above 1.
double worstDifference(const ImageBuffer& expected, const ImageBuffer& actual) {
    REQUIRE(expected.size() == actual.size());
    const auto want = expected.samples<float>();
    const auto got = actual.samples<float>();
    double worst = 0.0;
    for (std::size_t index = 0; index < want.size(); ++index) {
        const double scale = std::max(std::abs(static_cast<double>(want[index])), 1.0);
        worst = std::max(worst, std::abs(static_cast<double>(want[index]) - got[index]) / scale);
    }
    return worst;
}

/// @brief Tells whether two images hold the same samples, bit for bit.
bool sameSamples(const ImageBuffer& first, const ImageBuffer& second) {
    if (first.size() != second.size() || first.format() != second.format()) {
        return false;
    }
    const auto left = first.bytes();
    const auto right = second.bytes();
    return std::equal(left.begin(), left.end(), right.begin(), right.end());
}

/// @brief Settings with a custom white balance away from the fixture's own.
DevelopSettings balancedAt(float kelvin, float tint) {
    DevelopSettings settings;
    settings.color.whiteBalance = WhiteBalanceMode::Custom;
    settings.color.temperature = kelvin;
    settings.color.tint = tint;
    return settings;
}

/// @brief Makes a vignetting profile by hand, so that the lens pass does something.
LensCorrection falloff(double aspect) {
    LensCorrection correction;
    correction.aspect = aspect;
    correction.vignetting.resize(lensTableNodes);
    for (std::size_t node = 0; node < lensTableNodes; ++node) {
        const double radius = static_cast<double>(node) / (lensTableNodes - 1);
        correction.vignetting[node] = static_cast<float>(1.0 + 0.6 * radius * radius);
    }
    return withFillScale(std::move(correction));
}

} // namespace

TEST_CASE("A linear render of a RAW with default settings and noise reduction off returns the "
          "decoded camera values, upright",
          "[develop][linear]") {
    // The rotated fixture carries orientation 6 (rotate 90 clockwise).
    const ImageBuffer source = dimmed("linear-32x24-rotated.dng", 0.45F);
    REQUIRE(source.orientation() == ImageOrientation::Rotate90);
    const DevelopState state;
    REQUIRE(state.settings.noiseReduction == NoiseReductionSettings{});

    const ImageBuffer linear = develop(source, state, LensCorrection{}, linearRequest());
    REQUIRE(linear.orientation() == ImageOrientation::Normal);
    REQUIRE(linear.encoding() == source.encoding());
    REQUIRE(linear.size() == ImageSize{24, 32});
    const std::uint32_t lastRow = source.size().height - 1;
    for (std::uint32_t y = 0; y < linear.size().height; ++y) {
        for (std::uint32_t x = 0; x < linear.size().width; ++x) {
            // A quarter-turn copies samples, and the chain is the identity.
            CAPTURE(x, y);
            REQUIRE(pixelOf(linear, x, y) == pixelOf(source, y, lastRow - x));
        }
    }
}

TEST_CASE("A blown pixel comes out neutral at its largest white-balanced channel times the "
          "Exposure gain; a pixel more than 1 EV below the clip is untouched",
          "[develop][linear][clip]") {
    const CameraNative camera = cameraOf("linear-32x24-warmwb.dng");
    const Colour blown{1.0F, 1.0F, 1.0F};
    const Colour edge{0.8F, 1.0F, 1.0F}; // in the band: least channel 0.8
    const Colour below{0.45F, 0.3F, 0.2F};
    const ImageBuffer source = rowOf(camera, {blown, edge, below});

    DevelopSettings settings = balancedAt(3200.0F, 12.0F);
    const Gains delta = whiteBalanceDelta(camera, settings.color);
    // The test means something only when the new white balance would give a blown pixel a cast.
    REQUIRE(std::abs(delta[0] - delta[2]) > 0.1F);
    const float largest = std::max({delta[0], delta[1], delta[2]});

    for (const float exposure : {-1.0F, 0.0F, 1.5F}) {
        CAPTURE(exposure);
        settings.tone.exposure = exposure;
        const float gain = std::exp2(exposure);
        const ImageBuffer linear =
            develop(source, DevelopState{settings}, LensCorrection{}, linearRequest());

        const auto neutral = pixelOf(linear, 0, 0);
        CHECK(neutral[0] == neutral[1]);
        CHECK(neutral[1] == neutral[2]);
        CHECK(close(gain * largest, neutral[0], 1e-6));

        // Partly blown: moved toward its largest channel by the same signal.
        const float s = clipSignal(clipBandLowValue, edge);
        REQUIRE(s > 0.0F);
        REQUIRE(s < 1.0F);
        const auto moved = pixelOf(linear, 1, 0);
        const std::array<float, 3> gained{gain * delta[0] * edge[0], gain * delta[1] * edge[1],
                                          gain * delta[2] * edge[2]};
        const float top = std::max({gained[0], gained[1], gained[2]});
        for (std::size_t channel = 0; channel < 3; ++channel) {
            CAPTURE(channel);
            CHECK(close(gained[channel] + s * (top - gained[channel]), moved[channel], 1e-6));
        }

        const auto untouched = pixelOf(linear, 2, 0);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            CAPTURE(channel);
            CHECK(close(gain * delta[channel] * below[channel], untouched[channel], 1e-6));
        }
        CHECK(neutral[3] == 1.0F);
    }

    // The developed render of the same pixels keeps blending to white.
    CHECK(planFor(source, DevelopState{settings}, LensCorrection{}).pointwise.clipTarget ==
          ClipTarget::White);
}

TEST_CASE("White balance is a camera-channel gain, and appliedMultipliers says which",
          "[develop][linear]") {
    const ImageBuffer source = dimmed("linear-32x24-skewed.dng", 0.45F);
    const CameraNative camera = std::get<CameraNative>(source.encoding());
    const DevelopSettings settings = balancedAt(4300.0F, -8.0F);
    const Gains delta = whiteBalanceDelta(camera, settings.color);
    REQUIRE(std::abs(delta[0] - 1.0F) > 0.05F);

    const ImageBuffer linear =
        develop(source, DevelopState{settings}, LensCorrection{}, linearRequest());
    for (std::uint32_t y = 0; y < source.size().height; y += 5) {
        for (std::uint32_t x = 0; x < source.size().width; ++x) {
            const auto in = pixelOf(source, x, y);
            const auto out = pixelOf(linear, x, y);
            CAPTURE(x, y);
            for (std::size_t channel = 0; channel < 3; ++channel) {
                REQUIRE(close(in[channel] * delta[channel], out[channel], 1e-6));
            }
        }
    }

    // The camera is the source's; the applied multipliers are the gains the custom light wants.
    const auto& tagged = std::get<CameraNative>(linear.encoding());
    CHECK(tagged.toWorking == camera.toWorking);
    CHECK(tagged.daylightScale == camera.daylightScale);
    CHECK(tagged.asShotMultipliers == camera.asShotMultipliers);
    const Gains wanted = whiteBalanceGains(camera, ColourTemperature{4300.0F, -8.0F});
    for (std::size_t channel = 0; channel < 3; ++channel) {
        CAPTURE(channel);
        CHECK(close(wanted[channel], tagged.appliedMultipliers[channel], 1e-5));
    }
    CHECK(tagged == linearEncodingOf(source.encoding(), DevelopState{settings}));

    // As Shot leaves the encoding as it was.
    CHECK(std::get<CameraNative>(
              develop(source, DevelopState{}, LensCorrection{}, linearRequest()).encoding()) ==
          camera);
}

TEST_CASE("Exposure is a plain gain: +1 EV doubles every value", "[develop][linear]") {
    const ImageBuffer source = dimmed("linear-32x24-warmwb.dng", 0.45F);
    const auto render = [&source](float exposure) {
        DevelopSettings settings;
        settings.tone.exposure = exposure;
        return develop(source, DevelopState{settings}, LensCorrection{}, linearRequest());
    };
    const ImageBuffer level = render(0.0F);
    const ImageBuffer doubled = render(1.0F);
    const ImageBuffer halved = render(-1.0F);
    const auto base = level.samples<float>();
    const auto up = doubled.samples<float>();
    const auto down = halved.samples<float>();
    for (std::size_t index = 0; index < base.size(); ++index) {
        CAPTURE(index);
        if (index % 4 == 3) {
            REQUIRE(up[index] == 1.0F);
            continue;
        }
        REQUIRE(up[index] == 2.0F * base[index]);
        REQUIRE(down[index] == 0.5F * base[index]);
    }
    // Exposure has no field in the encoding: it is in the pixels.
    CHECK(doubled.encoding() == level.encoding());
}

TEST_CASE("Tone, curves, base look, colour, masks, vignette and grain change nothing",
          "[develop][linear]") {
    const ImageBuffer source = dimmed("linear-32x24-skewed.dng", 0.45F);

    DevelopSettings settings;
    settings.tone.contrast = 40.0F;
    settings.tone.highlights = -50.0F;
    settings.tone.shadows = 30.0F;
    settings.tone.whites = 20.0F;
    settings.tone.blacks = -20.0F;
    settings.tone.filmicHighlights = 90.0F;
    settings.tone.baseLook.token = "standard";
    settings.presence = {.texture = 30.0F, .clarity = 40.0F, .dehaze = 50.0F};
    settings.toneCurve.luma.points = {{0.0F, 0.1F}, {0.5F, 0.6F}, {1.0F, 1.0F}};
    settings.toneCurve.red.points = {{0.0F, 0.0F}, {0.4F, 0.5F}, {1.0F, 1.0F}};
    settings.color.saturation = 40.0F;
    settings.color.vibrance = -30.0F;
    settings.hsl.orange = {.hue = 20.0F, .saturation = -30.0F, .luminance = 10.0F};
    settings.blackAndWhite.convertToGrayscale = true;
    settings.colorGrading.shadows = {.hue = 200.0F, .saturation = 40.0F};
    settings.effects.vignette.amount = -60.0F;
    settings.effects.grain.amount = 50.0F;
    LocalAdjustment adjustment;
    adjustment.shape = RadialMask{.centre = {0.5F, 0.5F},
                                  .radiusX = maximumMaskRadius,
                                  .radiusY = maximumMaskRadius,
                                  .angle = 0.0F,
                                  .feather = 0.0F};
    adjustment.deltas.exposure = -1.0F;
    adjustment.deltas.saturation = 50.0F;
    const DevelopState busy = withLocalAdjustmentAdded(DevelopState{settings}, adjustment);
    REQUIRE(busy.localAdjustments.size() == 1);

    // Every one of them changes a developed render...
    REQUIRE_FALSE(sameSamples(develop(source, busy, LensCorrection{}),
                              develop(source, DevelopState{}, LensCorrection{})));

    // ... and none a linear one, in the plan or in the pixels.
    const ProcessingPlan plain = planFor(source, DevelopState{}, LensCorrection{}, linearRequest());
    const ProcessingPlan planned = planFor(source, busy, LensCorrection{}, linearRequest());
    CHECK(planned.pointwise == plain.pointwise);
    CHECK(planned.effects == EffectsPlan{});
    CHECK(planned.pointwise.local.empty());
    CHECK_FALSE(planned.pointwise.presence.active());
    CHECK(planned.pointwise.toWorking == Matrix3::identity());
    CHECK(sameSamples(develop(source, busy, LensCorrection{}, linearRequest()),
                      develop(source, DevelopState{}, LensCorrection{}, linearRequest())));
}

TEST_CASE("Noise reduction, lens corrections, spots, crop and resize apply as in a developed "
          "render",
          "[develop][linear]") {
    // Dim enough that the vignetting correction keeps every pixel below the clip band.
    const ImageBuffer source = dimmed("bayer-detail-32x24.dng", 0.25F);
    const ImageBuffer plain = develop(source, DevelopState{}, LensCorrection{}, linearRequest());

    SECTION("noise reduction, lens corrections and spots: the linear render is the source as the "
            "chain receives it") {
        DevelopState state = test::stateWithSpots();
        state.settings.noiseReduction.luminance = 60.0F;
        state.settings.noiseReduction.color = 40.0F;
        const LensCorrection lens = falloff(32.0 / 24.0);

        const ImageBuffer linear = develop(source, state, lens, linearRequest());
        const ImageBuffer beforeChain = developUntil(source, state, lens, Stage::Spots).readBack();
        CHECK(worstDifference(beforeChain, linear) <= 1e-6);
        CHECK_FALSE(sameSamples(linear, plain));
        // Each of the three on its own changes the render too: a clone of the bright side onto
        // the dark one, ...
        DevelopState spotsOnly;
        spotsOnly.spots = {Spot{.id = SpotId{1},
                                .destination = {0.2F, 0.8F},
                                .source = {0.8F, 0.2F},
                                .radius = 0.1F,
                                .feather = 0.0F,
                                .mode = SpotMode::Clone}};
        spotsOnly.nextSpotId = SpotId{2};
        CHECK_FALSE(
            sameSamples(develop(source, spotsOnly, LensCorrection{}, linearRequest()), plain));
        // ... noise reduction, ...
        DevelopState denoised;
        denoised.settings.noiseReduction = state.settings.noiseReduction;
        CHECK_FALSE(
            sameSamples(develop(source, denoised, LensCorrection{}, linearRequest()), plain));
        // ... and the lens.
        CHECK_FALSE(sameSamples(develop(source, DevelopState{}, lens, linearRequest()), plain));
    }

    SECTION("crop") {
        DevelopSettings settings;
        settings.geometry.crop.rectangle =
            UprightCropRect{.left = 0.25, .top = 0.25, .right = 0.75, .bottom = 0.75};
        const DevelopState state{settings};
        const ImageBuffer cropped = develop(source, state, LensCorrection{}, linearRequest());
        REQUIRE(cropped.size() == develop(source, state, LensCorrection{}).size());
        REQUIRE(cropped.size() == ImageSize{16, 12});
        for (std::uint32_t y = 0; y < cropped.size().height; ++y) {
            for (std::uint32_t x = 0; x < cropped.size().width; ++x) {
                CAPTURE(x, y);
                REQUIRE(pixelOf(cropped, x, y) == pixelOf(plain, x + 8, y + 6));
            }
        }
    }

    SECTION("resize") {
        const RenderRequest half{.size = RenderRequest::Scale{0.5}};
        const ImageBuffer resized =
            develop(source, DevelopState{}, LensCorrection{}, linearRequest(half));
        REQUIRE(resized.size() == develop(source, DevelopState{}, LensCorrection{}, half).size());
        const ImageBuffer expected =
            resample(plain.clone(), {16, 12}, ResizeFilter::Lanczos3, true);
        CHECK(worstDifference(expected, resized) <= 1e-6);
        CHECK(resized.encoding() == plain.encoding());
    }
}

TEST_CASE("A linear render of a JPEG is refused", "[develop][linear]") {
    const ImageBuffer jpeg = loadImage(test::fixture("testcard-61x41-srgb8.png"));
    REQUIRE(isWorkingEncoding(jpeg.encoding()));
    using Catch::Matchers::ContainsSubstring;
    REQUIRE_THROWS_WITH(develop(jpeg, DevelopState{}, LensCorrection{}, linearRequest()),
                        ContainsSubstring("needs a RAW"));
    // Refused for that, before a setting a developed render could not resolve either.
    REQUIRE_THROWS_WITH(
        develop(jpeg, DevelopState{balancedAt(4000.0F, 0.0F)}, LensCorrection{}, linearRequest()),
        ContainsSubstring("needs a RAW"));
    REQUIRE_THROWS_AS(planFor(jpeg, DevelopState{}, LensCorrection{}, linearRequest()),
                      std::invalid_argument);
    REQUIRE_THROWS_AS(linearEncodingOf(jpeg.encoding(), DevelopState{}), std::invalid_argument);

    // The renderer plans on the host first, so the input fails whatever the device.
    Renderer renderer(DevicePolicy{.preference = DevicePreference::Cpu}, nullptr,
                      DeviceEnvironment{});
    REQUIRE_THROWS_AS(renderer.develop(jpeg, DevelopState{}, LensCorrection{}, linearRequest()),
                      std::invalid_argument);
}

TEST_CASE("The linear render is tagged CameraNative, and developing it with the linear base look "
          "and nothing else equals developing the source with the same white balance, Exposure, "
          "lens and noise reduction and the linear base look",
          "[develop][linear]") {
    // The skewed camera's matrix is not the identity, so the matrix must be left to the second
    // develop for the two to agree.
    const ImageBuffer source = dimmed("linear-32x24-skewed.dng", 0.3F);
    DevelopSettings settings = balancedAt(4600.0F, 6.0F);
    settings.tone.exposure = 0.7F;
    // No shoulder, so that neither side blends clipped pixels.
    settings.tone.filmicHighlights = 0.0F;
    settings.noiseReduction.luminance = 30.0F;
    REQUIRE(settings.tone.baseLook.token == linearBaseLook);
    const LensCorrection lens = falloff(32.0 / 24.0);

    const ImageBuffer linear = develop(source, DevelopState{settings}, lens, linearRequest());
    REQUIRE(std::holds_alternative<CameraNative>(linear.encoding()));

    DevelopSettings nothing;
    nothing.tone.filmicHighlights = 0.0F;
    const ImageBuffer again = develop(linear, DevelopState{nothing}, LensCorrection{});
    const ImageBuffer direct = develop(source, DevelopState{settings}, lens);
    CHECK(isWorkingEncoding(again.encoding()));
    CHECK(worstDifference(direct, again) <= 1e-5);
}

TEST_CASE("developUntil refuses a linear request", "[develop][linear][checkpoint]") {
    const auto source =
        std::make_shared<const ImageBuffer>(dimmed("linear-32x24-warmwb.dng", 0.45F));
    using Catch::Matchers::ContainsSubstring;
    for (const Stage stop : {Stage::Denoise, Stage::Pointwise, Stage::Effects}) {
        CAPTURE(static_cast<int>(stop));
        REQUIRE_THROWS_WITH(
            developUntil(*source, DevelopState{}, LensCorrection{}, stop, linearRequest()),
            ContainsSubstring("linear render"));
    }
    const RenderCheckpoint developed =
        developUntil(*source, DevelopState{}, LensCorrection{}, Stage::Denoise);
    REQUIRE_THROWS_AS(resumeFrom(developed, *source, DevelopState{}, LensCorrection{},
                                 Stage::Effects, linearRequest()),
                      std::invalid_argument);
    CheckpointLadder ladder;
    REQUIRE_THROWS_AS(
        resumeOrDevelop(ladder, source, DevelopState{}, LensCorrection{}, linearRequest()),
        std::invalid_argument);
}

TEST_CASE("A developed render is unchanged", "[develop][linear][plan]") {
    const ImageBuffer source = dimmed("linear-32x24-warmwb.dng", 1.0F);
    const ProcessingPlan developed = planFor(source, DevelopState{}, LensCorrection{});
    CHECK(developed.rendering == Rendering::Developed);
    CHECK(developed.pointwise.clipTarget == ClipTarget::White);
    CHECK(RenderRequest{}.rendering == Rendering::Developed);

    // A linear plan never serves as a developed one, even where its first blocks agree.
    const ProcessingPlan linear =
        planFor(source, DevelopState{}, LensCorrection{}, linearRequest());
    CHECK(linear.rendering == Rendering::LinearCamera);
    CHECK(linear.denoise == developed.denoise);
    CHECK_FALSE(prefixMatches(linear, developed, Stage::Denoise));
    CHECK(prefixMatches(linear, linear, Stage::Effects));
    // A stop before the resize still plans the linear block.
    CHECK(plannedRequest(linearRequest(), Stage::Denoise).rendering == Rendering::LinearCamera);

    // The default blend is whitenClipped's, bit for bit.
    PointwisePlan pointwise;
    pointwise.clipBandLow = clipBandLowValue;
    const Colour sourceColour{0.9F, 0.95F, 1.0F};
    const Colour colour{0.7F, 0.8F, 0.6F};
    const Colour blended =
        blendClipped(pointwise.clipTarget, pointwise.clipBandLow, sourceColour, colour);
    const Colour whitened = whitenClipped(pointwise.clipBandLow, sourceColour, colour);
    CHECK(blended == whitened);
}

TEST_CASE("The renderer tags a linear render as develop does", "[develop][linear][renderer]") {
    const ImageBuffer source = dimmed("linear-32x24-warmwb.dng", 0.45F);
    const DevelopState state{balancedAt(5200.0F, 0.0F)};
    Renderer renderer(DevicePolicy{.preference = DevicePreference::Cpu}, nullptr,
                      DeviceEnvironment{});
    const RenderOutcome outcome =
        renderer.develop(source, state, LensCorrection{}, linearRequest());
    CHECK_FALSE(outcome.onGpu);
    CHECK(outcome.image.encoding() == ColorEncoding(linearEncodingOf(source.encoding(), state)));
    CHECK(sameSamples(outcome.image, develop(source, state, LensCorrection{}, linearRequest())));
}
