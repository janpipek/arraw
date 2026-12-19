#include "PointwisePlan.h"
#include "ProcessingPlan.h"
#include "TonePlan.h"
#include "support/Fixtures.h"

#include <ColorEncoding.h>
#include <Develop.h>
#include <DevelopSettings.h>
#include <DevelopState.h>
#include <ImageBuffer.h>
#include <ImageImport.h>
#include <LocalAdjustmentEdits.h>
#include <LocalAdjustments.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>

using namespace arraw;

// Blown areas stay white (ADR 061): the clip signal, the blend and where it applies. The GPU's
// mirror is in tests/gpu/test_GpuPointwise.cpp.

namespace {

constexpr std::uint32_t rampWidth = 33;
constexpr std::uint32_t rampHeight = 6;

/// @brief Compares two floats bit for bit.
bool sameBits(float first, float second) {
    return std::bit_cast<std::uint32_t>(first) == std::bit_cast<std::uint32_t>(second);
}

/// @brief Builds a grey ramp from 0 to 1 whose last column is clipped, in the fixture's camera
/// encoding.
///
/// Every row is the same, so that Presence has something to measure; a RAW's decode clips every
/// white-balanced channel at 1, so the last column is the sensor's saturation.
ImageBuffer rampOf(const ColorEncoding& encoding) {
    ImageBuffer image({rampWidth, rampHeight}, PixelFormat::RgbaF32, encoding);
    const auto samples = image.samples<float>();
    for (std::uint32_t y = 0; y < rampHeight; ++y) {
        for (std::uint32_t x = 0; x < rampWidth; ++x) {
            const float value = static_cast<float>(x) / static_cast<float>(rampWidth - 1);
            float* pixel = &samples[(static_cast<std::size_t>(y) * rampWidth + x) * 4];
            pixel[0] = pixel[1] = pixel[2] = value;
            pixel[3] = 1.0F;
        }
    }
    return image;
}

/// @brief Reads the camera encoding of a committed fixture, which has a real matrix and white
/// balance.
ColorEncoding fixtureCamera() {
    return loadImage(test::fixture("linear-32x24-warmwb.dng")).encoding();
}

/// @brief Reads one pixel's colour.
Colour pixelOf(const ImageBuffer& image, std::uint32_t x, std::uint32_t y) {
    const auto samples = image.samples<float>();
    const float* pixel = &samples[(static_cast<std::size_t>(y) * image.size().width + x) * 4];
    return {pixel[0], pixel[1], pixel[2]};
}

/// @brief Requires every pixel of the clipped column to be exactly white.
void requireClippedWhite(const DevelopState& state) {
    const ImageBuffer developed = develop(rampOf(fixtureCamera()), state, LensCorrection{});
    for (std::uint32_t y = 0; y < rampHeight; ++y) {
        const Colour pixel = pixelOf(developed, rampWidth - 1, y);
        CAPTURE(y, pixel[0], pixel[1], pixel[2]);
        REQUIRE(sameBits(pixel[0], 1.0F));
        REQUIRE(sameBits(pixel[1], 1.0F));
        REQUIRE(sameBits(pixel[2], 1.0F));
    }
}

/// @brief Measures a colour's chroma as its channel spread.
float spreadOf(const Colour& colour) {
    return std::max({colour[0], colour[1], colour[2]}) -
           std::min({colour[0], colour[1], colour[2]});
}

} // namespace

TEST_CASE("The clip blend is planned for a RAW with a shoulder and for nothing else",
          "[clip][plan]") {
    const ColorEncoding camera = fixtureCamera();
    CHECK(planFor(camera, DevelopState{}).pointwise.clipBandLow == clipBandLowValue);

    DevelopSettings noShoulder;
    noShoulder.tone.filmicHighlights = 0.0F;
    CHECK(planFor(camera, DevelopState{noShoulder}).pointwise.clipBandLow == 0.0F);

    // A JPEG or a TIFF reaches the chain in the working encoding: a file's white is not a
    // sensor's saturation, and a working-space value is just a number.
    CHECK(planFor(workingEncoding, DevelopState{}).pointwise.clipBandLow == 0.0F);

    // The field is the plan's own, so the render digest and the checkpoint keys follow it.
    CHECK_FALSE(planFor(camera, DevelopState{}).pointwise ==
                planFor(camera, DevelopState{noShoulder}).pointwise);
}

TEST_CASE("whitenClipped leaves everything below the band bit for bit", "[clip]") {
    // Source values up to the band's low end, with colours that need not match them.
    for (int step = 0; step <= 100; ++step) {
        const float least = clipBandLowValue * static_cast<float>(step) / 100.0F;
        const Colour source{least, least + 0.3F, least * 2.0F + 0.1F};
        const Colour colour{0.12F * static_cast<float>(step) / 50.0F, 0.4F, 0.97F};
        const Colour result = whitenClipped(clipBandLowValue, source, colour);
        CAPTURE(least);
        for (std::size_t channel = 0; channel < 3; ++channel) {
            REQUIRE(sameBits(result[channel], colour[channel]));
        }
    }
    // Off is off, whatever the source.
    const Colour untouched = whitenClipped(0.0F, {1.0F, 1.0F, 1.0F}, {0.2F, 0.3F, 0.4F});
    CHECK(untouched == Colour{0.2F, 0.3F, 0.4F});
}

TEST_CASE("whitenClipped reaches white at the clip, never lowers a value and never adds chroma",
          "[clip]") {
    for (int step = 0; step <= 200; ++step) {
        const float least = static_cast<float>(step) / 200.0F;
        const Colour source{least, least, least + (1.0F - least) * 0.5F};
        for (const Colour colour : {Colour{0.1F, 0.1F, 0.1F}, Colour{0.9F, 0.4F, 0.2F},
                                    Colour{0.99F, 0.98F, 1.0F}, Colour{0.3F, 0.7F, 0.95F}}) {
            const Colour result = whitenClipped(clipBandLowValue, source, colour);
            CAPTURE(least, colour[0], colour[1], colour[2]);
            for (std::size_t channel = 0; channel < 3; ++channel) {
                REQUIRE(result[channel] >= colour[channel]);
                REQUIRE(result[channel] <= 1.0F);
            }
            // Chroma spread never grows in a changed pixel.
            REQUIRE(spreadOf(result) <= spreadOf(colour));
            if (least >= clipBandHigh) {
                REQUIRE(result == Colour{1.0F, 1.0F, 1.0F});
            }
        }
    }
    // The band is monotone in the source.
    float previous = 0.0F;
    for (int step = 0; step <= 1000; ++step) {
        const float least = static_cast<float>(step) / 1000.0F;
        const float value =
            whitenClipped(clipBandLowValue, {least, least, least}, {0.0F, 0.0F, 0.0F})[0];
        REQUIRE(value >= previous);
        previous = value;
    }
}

TEST_CASE("A clipped RAW pixel is exactly white however it is developed", "[clip][develop]") {
    for (const char* look : {"standard", "linear"}) {
        for (const float exposure : {-2.0F, 0.0F, 2.0F}) {
            DevelopSettings settings;
            settings.tone.baseLook = {look};
            settings.tone.exposure = exposure;
            CAPTURE(look, exposure);
            requireClippedWhite(DevelopState{settings});
        }
    }

    SECTION("under Dehaze") {
        DevelopSettings settings;
        settings.presence.dehaze = 60.0F;
        requireClippedWhite(DevelopState{settings});
        settings.tone.exposure = -2.0F;
        requireClippedWhite(DevelopState{settings});
    }

    SECTION("under a mask that lowers Exposure") {
        DevelopSettings settings;
        LocalAdjustment adjustment;
        adjustment.shape = RadialMask{.centre = {0.5F, 0.5F},
                                      .radiusX = maximumMaskRadius,
                                      .radiusY = maximumMaskRadius,
                                      .angle = 0.0F,
                                      .feather = 0.0F};
        adjustment.deltas.exposure = -1.0F;
        adjustment.deltas.dehaze = 40.0F;
        requireClippedWhite(withLocalAdjustmentAdded(DevelopState{settings}, adjustment));
    }

    SECTION("at a warm white balance") {
        for (const float kelvin : {3000.0F, 9000.0F}) {
            DevelopSettings settings;
            settings.color.whiteBalance = WhiteBalanceMode::Custom;
            settings.color.temperature = kelvin;
            settings.tone.exposure = -1.0F;
            CAPTURE(kelvin);
            requireClippedWhite(DevelopState{settings});
        }
    }

    SECTION("under tone curves and Basic Tone") {
        DevelopSettings settings;
        settings.tone.highlights = -100.0F;
        settings.tone.whites = -100.0F;
        settings.tone.contrast = -50.0F;
        requireClippedWhite(DevelopState{settings});
    }
}

TEST_CASE("A stop down still darkens a pixel below the band", "[clip][develop]") {
    const ColorEncoding camera = fixtureCamera();
    DevelopSettings darker;
    darker.tone.exposure = -1.0F;
    const ImageBuffer before = develop(rampOf(camera), DevelopState{}, LensCorrection{});
    const ImageBuffer after = develop(rampOf(camera), DevelopState{darker}, LensCorrection{});
    const std::uint32_t belowBand = static_cast<std::uint32_t>(0.3F * (rampWidth - 1));
    CHECK(pixelOf(after, belowBand, 0)[1] < pixelOf(before, belowBand, 0)[1] * 0.8F);
    // In the band the blend lifts it, so a stop down is not a stop down, but it never darkens
    // below what the shoulder alone would give.
    for (std::uint32_t x = 0; x < rampWidth; ++x) {
        CHECK(pixelOf(after, x, 0)[1] <= pixelOf(before, x, 0)[1]);
    }
}

TEST_CASE("Below the band a developed RAW is what it was before the blend", "[clip][develop]") {
    // ADR 010's bits: the plan with the blend off renders the same pixels below the band.
    const ColorEncoding camera = fixtureCamera();
    for (const float exposure : {-2.0F, 0.0F, 1.0F}) {
        DevelopSettings settings;
        settings.tone.exposure = exposure;
        ProcessingPlan withOn = planFor(camera, DevelopState{settings});
        ProcessingPlan withOff = withOn;
        withOff.pointwise.clipBandLow = 0.0F;
        for (int step = 0; step <= 100; ++step) {
            const float least = clipBandLowValue * static_cast<float>(step) / 100.0F;
            const Colour source{least, least * 0.9F + 0.01F, least};
            CAPTURE(exposure, least);
            const Colour a = developPixel(withOn.pointwise, source);
            const Colour b = developPixel(withOff.pointwise, source);
            for (std::size_t channel = 0; channel < 3; ++channel) {
                REQUIRE(sameBits(a[channel], b[channel]));
            }
        }
    }
}

TEST_CASE("A JPEG-like source and Filmic Highlights 0 keep ADR 010's result", "[clip][develop]") {
    // A source whose 1 is a file's white, not a sensor's, is not whitened: it keeps the shoulder's
    // light grey.
    const ImageBuffer file = develop(rampOf(workingEncoding), DevelopState{}, LensCorrection{});
    CHECK(pixelOf(file, rampWidth - 1, 0)[1] < 1.0F);

    // With Filmic Highlights at 0 a blown area follows Exposure, as before.
    DevelopSettings settings;
    settings.tone.baseLook = {"linear"};
    settings.tone.filmicHighlights = 0.0F;
    settings.tone.exposure = -2.0F;
    const ImageBuffer raw =
        develop(rampOf(fixtureCamera()), DevelopState{settings}, LensCorrection{});
    const float white = pixelOf(raw, rampWidth - 1, 0)[1];
    CHECK(white < 0.3F);
    CHECK(white > 0.2F);
}

TEST_CASE("With the default colour noise reduction a clipped patch is white to within a level",
          "[clip][develop]") {
    // Colour noise reduction runs before the chain and can pull a little colour from a neighbour
    // into the edge of a clipped area (ADR 061, Consequences), so only the interior is exact.
    const ColorEncoding camera = fixtureCamera();
    constexpr std::uint32_t width = 48;
    constexpr std::uint32_t height = 12;
    ImageBuffer image({width, height}, PixelFormat::RgbaF32, camera);
    const auto samples = image.samples<float>();
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            float* pixel = &samples[(static_cast<std::size_t>(y) * width + x) * 4];
            const bool clipped = x >= width / 2;
            pixel[0] = clipped ? 1.0F : 0.15F;
            pixel[1] = clipped ? 1.0F : 0.4F;
            pixel[2] = clipped ? 1.0F : 0.9F;
            pixel[3] = 1.0F;
        }
    }
    const DevelopState state = defaultStateFor(camera);
    REQUIRE(reducesColorNoise(state.settings.noiseReduction));
    const ImageBuffer developed = develop(image, state, LensCorrection{});
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = width / 2; x < width; ++x) {
            const Colour pixel = pixelOf(developed, x, y);
            CAPTURE(x, y, pixel[0], pixel[1], pixel[2]);
            REQUIRE(std::min({pixel[0], pixel[1], pixel[2]}) > 0.98F);
        }
    }
}
