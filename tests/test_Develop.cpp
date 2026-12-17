#include "Resample.h"
#include "TonePlan.h"
#include "support/Fixtures.h"
#include "support/TestImages.h"

#include <Develop.h>
#include <ImageImport.h>
#include <WhiteBalance.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string_view>
#include <variant>

using namespace arraw;

namespace {

constexpr std::string_view neutralFixture = "linear-32x24-neutral.dng";
constexpr std::string_view skewedFixture = "linear-32x24-skewed.dng";
constexpr std::string_view skewedNoWbFixture = "linear-32x24-skewed-nowb.dng";
constexpr std::string_view testCard = "testcard-61x41-srgb8.png";

/// @brief Reads one pixel's four samples from a developed buffer.
std::span<const float> pixelAt(const ImageBuffer& image, std::uint32_t x, std::uint32_t y) {
    const auto samples = image.samples<float>();
    const auto base = (static_cast<std::size_t>(y) * image.size().width + x) * 4;
    return samples.subspan(base, 4);
}

} // namespace

TEST_CASE("Development ends in the working encoding, whatever it started in", "[develop]") {
    const auto raw = develop(loadImage(test::fixture(neutralFixture)), {}, LensCorrection{});
    const auto card = develop(loadImage(test::fixture(testCard)), {}, LensCorrection{});

    REQUIRE(isWorkingEncoding(raw.encoding()));
    REQUIRE(isWorkingEncoding(card.encoding()));
    REQUIRE(raw.format() == workingFormat);
    REQUIRE(card.format() == workingFormat);
    REQUIRE(raw.size() == ImageSize{32, 24});
}

TEST_CASE("Converting a RAW is all that happens below the knee", "[develop]") {
    /// The faithful conversion the command line's help text promises. The
    /// fixture's camera matrix is sRGB and its as-shot neutral is unity, so a
    /// stored ramp must arrive as the same ramp in unit float -- with the
    /// highlight roll-off out of the way, since the conversion is what is
    /// under test and the roll-off has a test of its own.
    const auto image =
        develop(loadImage(test::fixture(neutralFixture)),
                {.settings = {.tone = {.filmicHighlights = noFilmicHighlights}}}, LensCorrection{});
    const auto width = image.size().width;

    float worst = 0.0F;
    for (std::uint32_t x = 0; x < width; ++x) {
        const auto pixel = pixelAt(image, x, 0);
        const float expected = static_cast<float>(x) / static_cast<float>(width - 1);
        for (int channel = 0; channel < 3; ++channel) {
            worst = std::max(worst, std::abs(pixel[channel] - expected));
        }
        REQUIRE(pixel[3] == 1.0F);
    }
    CAPTURE(worst);
    REQUIRE(worst < 0.002F);
}

TEST_CASE("Exposure is a doubling per stop", "[develop]") {
    /// The multiply itself, with the shoulder off: it is the stage that bends
    /// a doubling back toward white, and here the doubling is the point.
    const auto source = test::rainbow({4, 2}, PixelFormat::RgbaU16, workingEncoding);

    const auto flat = develop(
        source, {.settings = {.tone = {.filmicHighlights = noFilmicHighlights}}}, LensCorrection{});
    const auto lifted = develop(
        source, {.settings = {.tone = {.exposure = 1.0F, .filmicHighlights = noFilmicHighlights}}},
        LensCorrection{});
    const auto dropped = develop(
        source, {.settings = {.tone = {.exposure = -1.0F, .filmicHighlights = noFilmicHighlights}}},
        LensCorrection{});

    for (std::size_t index = 0; index < flat.samples<float>().size(); index += 4) {
        for (std::size_t channel = 0; channel < 3; ++channel) {
            const float base = flat.samples<float>()[index + channel];
            REQUIRE(std::abs(lifted.samples<float>()[index + channel] - base * 2.0F) < 1e-5F);
            REQUIRE(std::abs(dropped.samples<float>()[index + channel] - base * 0.5F) < 1e-5F);
        }
    }
}

TEST_CASE("Highlights roll by default, and a whole photograph survives it", "[develop][tone]") {
    /// The shoulder is a stage of the chain rather than an effect to switch
    /// on (ADR 010), so a photograph developed with nothing set still has its
    /// brightest values bent toward white -- and everything below the knee
    /// arrives exactly as the conversion left it. A pixel within a stop of the
    /// sensor's clip is then blended toward white (ADR 061): never below what
    /// the shoulder alone gives, and exactly white once the source is clipped.
    /// The fixture is a neutral ramp, so a pixel's source value is the one the
    /// conversion leaves.
    const auto source = loadImage(test::fixture(neutralFixture));
    const auto rolled = develop(source, {}, LensCorrection{});
    const auto clipping = develop(
        source, {.settings = {.tone = {.filmicHighlights = noFilmicHighlights}}}, LensCorrection{});
    const float knee = shoulderKneeFor({});

    const auto width = rolled.size().width;
    bool anyRolled = false;
    bool anyBlended = false;
    for (std::uint32_t x = 0; x < width; ++x) {
        const float straight = pixelAt(clipping, x, 0)[1];
        const float bent = pixelAt(rolled, x, 0)[1];
        const float shoulder = rollHighlights(knee, {straight, straight, straight})[1];
        CAPTURE(x, straight);
        if (straight <= clipBandLowValue) {
            // Below the band: ADR 010's bits, whatever the shoulder does there.
            REQUIRE(bent == shoulder);
            if (straight <= 0.875F) {
                REQUIRE(bent == straight);
            }
        } else {
            REQUIRE(bent >= shoulder);
            REQUIRE(bent <= 1.0F);
        }
        if (straight >= 1.0F) {
            REQUIRE(bent == 1.0F);
        }
        anyRolled = anyRolled || shoulder < straight;
        anyBlended = anyBlended || bent > shoulder;
    }
    REQUIRE(anyRolled);
    REQUIRE(anyBlended);
}

TEST_CASE("Exposure leaves alpha alone", "[develop]") {
    auto source = test::rainbow({2, 1}, PixelFormat::RgbaU16, workingEncoding);
    source.samples<std::uint16_t>()[3] = 32768;

    const auto developed =
        develop(source, {.settings = {.tone = {.exposure = 2.0F}}}, LensCorrection{});

    /// No develop setting produces transparency, and a source that carried
    /// some keeps exactly what it had: four stops must not make it opaque.
    REQUIRE(std::abs(pixelAt(developed, 0, 0)[3] - 0.5F) < 1e-4F);
}

TEST_CASE("A working-encoded photograph passes through unchanged", "[develop]") {
    const auto source = test::rainbow({3, 2}, PixelFormat::RgbaF32, workingEncoding);

    const auto developed = develop(source, {}, LensCorrection{});

    const auto before = source.samples<float>();
    const auto after = developed.samples<float>();
    REQUIRE(before.size() == after.size());
    for (std::size_t index = 0; index < before.size(); ++index) {
        REQUIRE(std::abs(after[index] - before[index]) < 1e-6F);
    }
}

TEST_CASE("Development refuses an encoding it cannot start from", "[develop]") {
    /// Import converts everything it decodes into the working encoding, so an
    /// sRGB buffer arriving here means a photograph skipped that step.
    const auto source = test::rainbow({2, 2}, PixelFormat::RgbaU8, NamedEncoding::Srgb);

    REQUIRE_THROWS_AS(develop(source, {}, LensCorrection{}), std::invalid_argument);
}

TEST_CASE("A requested size resizes after geometry, exactly as a resample would",
          "[develop][size]") {
    const auto source = loadImage(test::fixture(testCard));
    for (const auto filter : {ResizeFilter::Lanczos3, ResizeFilter::Bilinear}) {
        DevelopSettings settings;
        settings.geometry.rotation = QuarterTurn::Clockwise90;
        const auto full = develop(source, DevelopState{settings}, LensCorrection{});
        const RenderRequest request{.size = RenderRequest::FitInside{20, 20}, .filter = filter};
        const auto sized = develop(source, DevelopState{settings}, LensCorrection{}, request);

        REQUIRE(sized.size() == resolvedSize(request, full.size()));
        REQUIRE(sized.size() == ImageSize{13, 20});
        const auto expected = resample(develop(source, DevelopState{settings}, LensCorrection{}),
                                       sized.size(), filter);
        const auto a = sized.samples<float>();
        const auto b = expected.samples<float>();
        REQUIRE(std::equal(a.begin(), a.end(), b.begin(), b.end()));
    }
}

TEST_CASE("A size that does not change the photograph leaves it alone", "[develop][size]") {
    const auto source = loadImage(test::fixture(testCard));
    const auto plain = develop(source, {}, LensCorrection{});
    const auto same =
        develop(source, {}, LensCorrection{}, {.size = RenderRequest::FitInside{4000, 4000}});
    const auto a = plain.samples<float>();
    const auto b = same.samples<float>();
    REQUIRE(same.size() == plain.size());
    REQUIRE(std::equal(a.begin(), a.end(), b.begin(), b.end()));
}

TEST_CASE("A crop ratio and a requested size compose", "[develop][size]") {
    const auto source = loadImage(test::fixture(testCard));
    DevelopSettings settings;
    settings.geometry.crop.aspect = CropRatio{1.0};

    const auto cropped = develop(source, DevelopState{settings}, LensCorrection{});
    REQUIRE(cropped.size().width == cropped.size().height);

    const auto sized = develop(source, DevelopState{settings}, LensCorrection{},
                               {.size = RenderRequest::FitInside{10, 10}});
    REQUIRE(sized.size() == ImageSize{10, 10});
    const auto scaled = develop(source, DevelopState{settings}, LensCorrection{},
                                {.size = RenderRequest::Scale{0.5}});
    REQUIRE(scaled.size() == resolvedSize({.size = RenderRequest::Scale{0.5}}, cropped.size()));
}

TEST_CASE("An invalid request fails before any work", "[develop][size]") {
    const auto source = test::rainbow({4, 4}, PixelFormat::RgbaU16, workingEncoding);

    REQUIRE_THROWS_AS(
        develop(source, {}, LensCorrection{}, {.size = RenderRequest::FitInside{0, 2}}),
        std::invalid_argument);
    REQUIRE_THROWS_AS(develop(source, {}, LensCorrection{}, {.size = RenderRequest::Scale{-1.0}}),
                      std::invalid_argument);
}

TEST_CASE("Asking for the light the camera saw changes nothing", "[develop]") {
    /// As Shot and a custom setting at the camera's own reading are the same
    /// photograph: the gains a temperature wants are divided by the gains the
    /// decode already applied, and those are the same numbers.
    const auto source = loadImage(test::fixture(skewedFixture));
    const auto* camera = std::get_if<CameraNative>(&source.encoding());
    REQUIRE(camera != nullptr);
    const auto asShot = asShotTemperature(*camera);

    const auto left = develop(source, {}, LensCorrection{});
    const auto right = develop(source,
                               {.settings = {.color = {.whiteBalance = WhiteBalanceMode::Custom,
                                                       .temperature = asShot.kelvin,
                                                       .tint = asShot.tint}}},
                               LensCorrection{});

    const auto before = left.samples<float>();
    const auto after = right.samples<float>();
    for (std::size_t index = 0; index < before.size(); ++index) {
        REQUIRE(std::abs(after[index] - before[index]) < 1e-4F);
    }
}

TEST_CASE("A lower temperature cools the developed photograph", "[develop]") {
    const auto source = loadImage(test::fixture(skewedFixture));

    const auto warm = develop(source,
                              {.settings = {.color = {.whiteBalance = WhiteBalanceMode::Custom,
                                                      .temperature = 3000.0F,
                                                      .tint = 0.0F}}},
                              LensCorrection{});
    const auto cool = develop(source,
                              {.settings = {.color = {.whiteBalance = WhiteBalanceMode::Custom,
                                                      .temperature = 9000.0F,
                                                      .tint = 0.0F}}},
                              LensCorrection{});

    /// Naming a warm light tells arraw to take red back out of the picture.
    const auto warmPixel = pixelAt(warm, 20, 12);
    const auto coolPixel = pixelAt(cool, 20, 12);
    REQUIRE(warmPixel[0] < coolPixel[0]);
    REQUIRE(warmPixel[2] > coolPixel[2]);
}

TEST_CASE("Tint moves without disturbing the temperature", "[develop]") {
    const auto source = loadImage(test::fixture(skewedFixture));

    const auto neutral = develop(source,
                                 {.settings = {.color = {.whiteBalance = WhiteBalanceMode::Custom,
                                                         .temperature = 5500.0F,
                                                         .tint = 0.0F}}},
                                 LensCorrection{});
    const auto magenta = develop(source,
                                 {.settings = {.color = {.whiteBalance = WhiteBalanceMode::Custom,
                                                         .temperature = 5500.0F,
                                                         .tint = 40.0F}}},
                                 LensCorrection{});

    /// A magenta shift is red and blue rising against green. Green is pinned
    /// at 1 in the *sensor's* channels, but the working space's green is a
    /// mixture of all three of them, so it moves a little too -- which is why
    /// the assertion is about the ratios rather than about green standing
    /// still.
    const auto before = pixelAt(neutral, 20, 12);
    const auto after = pixelAt(magenta, 20, 12);
    REQUIRE(after[0] / after[1] > before[0] / before[1]);
    REQUIRE(after[2] / after[1] > before[2] / before[1]);
}

TEST_CASE("An unset temperature or tint keeps the camera's own", "[develop]") {
    /// Two sliders, not one control: moving the temperature must not silently
    /// reset the tint, so an absent value means "leave that one alone".
    const auto source = loadImage(test::fixture(skewedFixture));
    const auto* camera = std::get_if<CameraNative>(&source.encoding());
    REQUIRE(camera != nullptr);
    const auto asShot = asShotTemperature(*camera);

    const auto partial = develop(
        source,
        {.settings = {.color = {.whiteBalance = WhiteBalanceMode::Custom, .temperature = 6000.0F}}},
        LensCorrection{});
    const auto spelled = develop(source,
                                 {.settings = {.color = {.whiteBalance = WhiteBalanceMode::Custom,
                                                         .temperature = 6000.0F,
                                                         .tint = asShot.tint}}},
                                 LensCorrection{});

    const auto left = partial.samples<float>();
    const auto right = spelled.samples<float>();
    for (std::size_t index = 0; index < left.size(); ++index) {
        REQUIRE(std::abs(left[index] - right[index]) < 1e-5F);
    }
}

TEST_CASE("A temperature is refused on a photograph with no sensor", "[develop]") {
    /// Kelvin is measured against a sensor's response. A JPEG has none, and
    /// gets the incremental setting instead, which is not implemented yet.
    const auto source = test::rainbow({2, 2}, PixelFormat::RgbaU16, workingEncoding);

    REQUIRE_THROWS_AS(develop(source,
                              {.settings = {.color = {.whiteBalance = WhiteBalanceMode::Custom,
                                                      .temperature = 4000.0F}}},
                              LensCorrection{}),
                      std::invalid_argument);
}

TEST_CASE("A file that recorded no white balance still develops from what it got", "[develop]") {
    /// The camera recorded nothing, so the decode substituted the daylight
    /// balance its matrix implies. What the photograph *is* balanced for is
    /// that substitute, and an unnamed setting has to be resolved from it --
    /// resolving from the recorded placeholder would move the colour the
    /// moment a photographer touched the tint.
    const auto source = loadImage(test::fixture(skewedNoWbFixture));
    const auto* camera = std::get_if<CameraNative>(&source.encoding());
    REQUIRE(camera != nullptr);

    /// The two readings genuinely differ on this camera, which is what makes
    /// the test able to fail.
    const auto recorded = asShotTemperature(*camera);
    const auto effective = temperatureForGains(*camera, camera->appliedMultipliers);
    REQUIRE(std::abs(recorded.kelvin - effective.kelvin) > 1000.0F);

    /// Naming only the tint must leave the temperature alone: the result has to
    /// match spelling out the effective temperature by hand.
    const auto partial = develop(
        source, {.settings = {.color = {.whiteBalance = WhiteBalanceMode::Custom, .tint = 20.0F}}},
        LensCorrection{});
    const auto spelled = develop(source,
                                 {.settings = {.color = {.whiteBalance = WhiteBalanceMode::Custom,
                                                         .temperature = effective.kelvin,
                                                         .tint = 20.0F}}},
                                 LensCorrection{});

    const auto left = partial.samples<float>();
    const auto right = spelled.samples<float>();
    for (std::size_t index = 0; index < left.size(); ++index) {
        REQUIRE(std::abs(left[index] - right[index]) < 1e-5F);
    }
}

TEST_CASE("Custom with nothing named is the photograph it already was", "[develop]") {
    const auto source = loadImage(test::fixture(skewedNoWbFixture));

    const auto asShot = develop(source, {}, LensCorrection{});
    const auto custom =
        develop(source, {.settings = {.color = {.whiteBalance = WhiteBalanceMode::Custom}}},
                LensCorrection{});

    const auto left = asShot.samples<float>();
    const auto right = custom.samples<float>();
    for (std::size_t index = 0; index < left.size(); ++index) {
        REQUIRE(left[index] == right[index]);
    }
}
