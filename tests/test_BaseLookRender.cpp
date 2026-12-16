#include "BaseLookCatalogue.h"
#include "ProcessingPlan.h"
#include "SampleConversion.h"
#include "ThumbnailCache.h"
#include "support/Fixtures.h"
#include "support/TempDir.h"

#include <BaseLooks.h>
#include <Develop.h>
#include <DevelopSettings.h>
#include <DevelopState.h>
#include <ImageBuffer.h>
#include <ImageImport.h>
#include <LocalAdjustmentEdits.h>
#include <LocalAdjustments.h>
#include <Sidecar.h>
#include <WhiteBalance.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

using namespace arraw;
using Catch::Approx;

/// Base looks in the chain (ADR 060, sections 2, 3 and 8): the baseline as a gain, the curve
/// first in the perceptual block, the pivot, masks and the picker. The catalogue and the setting
/// are tested in test_BaseLooks.cpp; the GPU's mirror in tests/gpu/test_GpuPointwise.cpp.

namespace {

/// @brief Settings under a look, with no shoulder so that nothing bends a bright result.
DevelopSettings under(std::string_view look) {
    DevelopSettings settings;
    settings.tone.baseLook = {std::string(look)};
    settings.tone.filmicHighlights = 0.0F;
    return settings;
}

const ColorEncoding cameraEncoding{CameraNative{}};

/// @brief A camera-native smooth coloured scene, different at every pixel.
ImageBuffer sceneOf(ImageSize size) {
    ImageBuffer image(size, workingFormat, cameraEncoding);
    const auto samples = image.samples<float>();
    for (std::uint32_t y = 0; y < size.height; ++y) {
        for (std::uint32_t x = 0; x < size.width; ++x) {
            const double u = x;
            const double v = y;
            const double shapes =
                0.5 * std::sin(u / 7.0) * std::cos(v / 5.0) + 0.3 * std::sin((u + v) / 11.0);
            const auto base = static_cast<float>(0.12 * std::exp2(shapes));
            float* pixel = &samples[(static_cast<std::size_t>(y) * size.width + x) * 4];
            pixel[0] = base * 1.2F;
            pixel[1] = base;
            pixel[2] = base * 0.7F;
            pixel[3] = 1.0F;
        }
    }
    return image;
}

float largestDifference(const ImageBuffer& first, const ImageBuffer& second) {
    const auto a = first.samples<float>();
    const auto b = second.samples<float>();
    float worst = 0.0F;
    for (std::size_t index = 0; index < a.size(); ++index) {
        worst = std::max(worst, std::abs(a[index] - b[index]));
    }
    return worst;
}

bool sameBits(float first, float second) {
    return std::bit_cast<std::uint32_t>(first) == std::bit_cast<std::uint32_t>(second);
}

float luminanceOf(const Colour& colour) {
    return colorspaces::workingLuminance[0] * colour[0] +
           colorspaces::workingLuminance[1] * colour[1] +
           colorspaces::workingLuminance[2] * colour[2];
}

} // namespace

TEST_CASE("Linear resolves to today's plan, bit for bit", "[baselook][plan]") {
    // Not a RAW's plan under Standard, and not a plan with the look left out: the same one.
    const ProcessingPlan linear = planFor(cameraEncoding, DevelopState{under("linear")});
    CHECK_FALSE(linear.pointwise.baseCurve.active);
    CHECK_FALSE(linear.pointwise.tone.shapesTone);
    CHECK(sameBits(linear.pointwise.tone.contrastPivot, greyPivot));
    CHECK(sameBits(linear.pointwise.tone.contrastScale, 1.0F));
    CHECK(linear.pointwise.toWorking == Matrix3::identity());

    DevelopSettings contrasted = under("linear");
    contrasted.tone.contrast = 40.0F;
    const ProcessingPlan plan = planFor(cameraEncoding, DevelopState{contrasted});
    CHECK(sameBits(plan.pointwise.tone.contrastScale,
                   std::pow(greyPivot, 1.0F - plan.pointwise.tone.contrastSlope)));
}

TEST_CASE("The frozen sidecars of earlier versions render as Linear", "[baselook][plan]") {
    for (const char* version : {"v1", "v2", "v3"}) {
        CAPTURE(version);
        const test::TempDir directory;
        const auto path = directory.file("IMG_1.dng");
        std::filesystem::copy_file(test::fixture("linear-32x24-neutral.dng"), path);
        std::filesystem::copy_file(
            test::fixture(std::string("sidecars/") + version + "/complete.xmp"),
            directory.file("IMG_1.xmp"));
        const auto read = readSidecar(path);
        REQUIRE(read);
        REQUIRE(read->state);
        REQUIRE(read->state->settings.tone.baseLook.token == linearBaseLook);
        const ProcessingPlan plan = planFor(cameraEncoding, *read->state);
        CHECK_FALSE(plan.pointwise.baseCurve.active);
        CHECK(sameBits(plan.pointwise.tone.contrastPivot, greyPivot));
        // The matrix carries no gain: it is the one Standard's is a gain times (ADR 060, 2a)...
        DevelopState standardState = *read->state;
        standardState.settings.tone.baseLook = {"standard"};
        const ProcessingPlan standard = planFor(cameraEncoding, standardState);
        const float gain = std::exp2(findBaseLook("standard")->baselineEv);
        for (std::size_t index = 0; index < 9; ++index) {
            CAPTURE(index);
            CHECK(plan.pointwise.toWorking.values[index] * gain ==
                  Approx(standard.pointwise.toWorking.values[index]).margin(1e-6));
        }
        // ...and a colour comes out of the tap as the chain spelled out without any look.
        const ImageBuffer scene = sceneOf({8, 6});
        // The tone settings alone, so that nothing of geometry or colour in the fixture moves a
        // pixel: what the earlier version wrote must come out of the chain without any look.
        DevelopState toneOnly;
        toneOnly.settings.tone = read->state->settings.tone;
        const ProcessingPlan toneOnlyPlan = planFor(cameraEncoding, toneOnly);
        const ImageBuffer tapped = sample(scene, toneOnly, LensCorrection{}, Tap::CurveInput);
        const auto in = scene.samples<float>();
        const auto out = tapped.samples<float>();
        for (std::size_t pixel = 0; pixel < in.size() / 4; ++pixel) {
            Colour colour = toneOnlyPlan.pointwise.toWorking *
                            Colour{in[pixel * 4], in[pixel * 4 + 1], in[pixel * 4 + 2]};
            const float exposure = toneOnlyPlan.pointwise.tone.exposureGain;
            colour = {colour[0] * exposure, colour[1] * exposure, colour[2] * exposure};
            colour = shapeTone(toneOnlyPlan.pointwise.tone, CurvePlan{}, colour);
            for (std::size_t channel = 0; channel < 3; ++channel) {
                CAPTURE(pixel, channel);
                CHECK(sameBits(out[pixel * 4 + channel], toPerceptualSigned(colour[channel])));
            }
        }
    }
}

TEST_CASE("Standard resolves to a gain in toWorking, a curve and a pivot", "[baselook][plan]") {
    const ProcessingPlan standard = planFor(cameraEncoding, DevelopState{under("standard")});
    const BaseLookDefinition& look = *findBaseLook("standard");
    const float gain = std::exp2(look.baselineEv);
    for (std::size_t index = 0; index < 9; ++index) {
        const float expected = (index % 4 == 0) ? gain : 0.0F;
        CHECK(standard.pointwise.toWorking.values[index] == Approx(expected));
    }
    REQUIRE(standard.pointwise.baseCurve.active);
    CHECK(standard.pointwise.baseCurve == curvePlanFor(look.curve));
    CHECK(standard.pointwise.tone.shapesTone);
    const float pivot = evaluateCurve(standard.pointwise.baseCurve, greyPivot);
    CHECK(sameBits(standard.pointwise.tone.contrastPivot, pivot));
    // Contrast at zero leaves the scale exactly one, whatever the pivot.
    CHECK(sameBits(standard.pointwise.tone.contrastScale, 1.0F));
    CHECK(pivot < greyPivot);
    CHECK(pivot > 0.2F);
}

TEST_CASE("A look is for a RAW only: a picture's plan ignores it", "[baselook][plan]") {
    const ProcessingPlan picture =
        planFor(ColorEncoding{workingEncoding}, DevelopState{under("standard")});
    const ProcessingPlan plain =
        planFor(ColorEncoding{workingEncoding}, DevelopState{under("linear")});
    CHECK(picture == plain);
}

TEST_CASE("An unknown look renders as the look it falls back to", "[baselook][plan]") {
    const ProcessingPlan newer = planFor(cameraEncoding, DevelopState{under("standard-3")});
    const ProcessingPlan standard = planFor(cameraEncoding, DevelopState{under("standard")});
    CHECK(newer == standard);
}

TEST_CASE("Exposure is unchanged by the look: Standard at e is Linear at e plus the baseline",
          "[baselook][exposure]") {
    const float baseline = findBaseLook("standard")->baselineEv;
    for (const float exposure : {-2.0F, 0.0F, 0.7F, 2.5F}) {
        CAPTURE(exposure);
        DevelopSettings standard = under("standard");
        standard.tone.exposure = exposure;
        DevelopSettings linear = under("linear");
        linear.tone.exposure = exposure + baseline;
        const ProcessingPlan a = planFor(cameraEncoding, DevelopState{standard});
        const ProcessingPlan b = planFor(cameraEncoding, DevelopState{linear});
        // The AfterExposure stop of the CPU chain: toWorking, then the exposure gain.
        for (const Colour colour : {Colour{0.1F, 0.2F, 0.05F}, Colour{0.9F, 0.4F, 0.2F}}) {
            const Colour first = a.pointwise.toWorking * colour;
            const Colour second = b.pointwise.toWorking * colour;
            for (std::size_t channel = 0; channel < 3; ++channel) {
                const float one = first[channel] * a.pointwise.tone.exposureGain;
                const float two = second[channel] * b.pointwise.tone.exposureGain;
                CHECK(one == Approx(two).epsilon(1e-5));
            }
        }
    }
}

TEST_CASE("Contrast leaves the look's image of grey where it was", "[baselook][pivot]") {
    // The perceptual value greyPivot is the luminance 0.18; the look moves it to L(greyPivot).
    constexpr float grey = 0.18F;
    for (const char* look : {"linear", "standard"}) {
        const ProcessingPlan reference = planFor(cameraEncoding, DevelopState{under(look)});
        // The source value that the baseline brings to the grey the pivot is the image of.
        const float source = grey / std::exp2(findBaseLook(look)->baselineEv);
        const Colour colour{source, source, source};
        const float expected = developPixel(reference.pointwise, colour)[1];
        for (const float contrast : {-100.0F, -40.0F, 40.0F, 100.0F}) {
            CAPTURE(look, contrast);
            DevelopSettings settings = under(look);
            settings.tone.contrast = contrast;
            const ProcessingPlan plan = planFor(cameraEncoding, DevelopState{settings});
            const float got = developPixel(plan.pointwise, colour)[1];
            CHECK(std::abs(got - expected) < 2e-6F);
        }
    }
}

TEST_CASE("The tone scale stays monotone under every look and every corner of ADR 013",
          "[baselook][tone]") {
    constexpr std::array corners{weakestToneControl, 0.0F, strongestToneControl};
    for (const BaseLookInfo& info : baseLooks()) {
        CAPTURE(info.id);
        float worstDrop = 0.0F;
        for (const float contrast : corners) {
            for (const float shadows : corners) {
                for (const float highlights : corners) {
                    for (const float blacks : corners) {
                        for (const float whites : corners) {
                            DevelopSettings settings = under(info.id);
                            settings.tone.contrast = contrast;
                            settings.tone.shadows = shadows;
                            settings.tone.highlights = highlights;
                            settings.tone.blacks = blacks;
                            settings.tone.whites = whites;
                            const ProcessingPlan plan =
                                planFor(cameraEncoding, DevelopState{settings});
                            float previous = -1.0F;
                            for (int step = 0; step <= 400; ++step) {
                                const float input = static_cast<float>(step) / 400.0F;
                                const float output =
                                    developPixel(plan.pointwise, {input, input, input})[1];
                                if (previous >= 0.0F) {
                                    worstDrop = std::min(worstDrop, output - previous);
                                }
                                previous = output;
                            }
                        }
                    }
                }
            }
        }
        CHECK(worstDrop >= 0.0F);
    }
}

TEST_CASE("The look does not change a colour's chromaticity", "[baselook][tone]") {
    const ProcessingPlan plan = planFor(cameraEncoding, DevelopState{under("standard")});
    const Colour colour{0.3F, 0.15F, 0.05F};
    const Colour out = developPixel(plan.pointwise, colour);
    // Tone scales the colour by a ratio, so the channel ratios survive.
    CHECK(out[0] / out[1] == Approx(colour[0] / colour[1]).epsilon(1e-4));
    CHECK(out[2] / out[1] == Approx(colour[2] / colour[1]).epsilon(1e-4));
    // And the luminance went through the curve, not around it.
    CHECK(luminanceOf(out) > 0.0F);
}

TEST_CASE("A mask of k on g is the global render at g plus k under Standard", "[baselook][local]") {
    const ImageBuffer source = sceneOf({40, 30});
    RadialMask everywhere{.centre = {0.5F, 0.5F},
                          .radiusX = maximumMaskRadius,
                          .radiusY = maximumMaskRadius,
                          .angle = 0.0F,
                          .feather = 0.0F};
    struct Row {
        const char* key;
        float global;
        float local;
    };
    const std::vector<Row> rows{{"exposure", 0.5F, 1.25F},   {"contrast", 20.0F, 35.0F},
                                {"contrast", -60.0F, 40.0F}, {"highlights", -10.0F, 40.0F},
                                {"shadows", 30.0F, 25.0F},   {"whites", 15.0F, 30.0F},
                                {"blacks", -25.0F, 60.0F}};
    const auto set = [](DevelopSettings& settings, std::string_view key, float value) {
        if (key == "exposure") {
            settings.tone.exposure = value;
        } else if (key == "contrast") {
            settings.tone.contrast = value;
        } else if (key == "highlights") {
            settings.tone.highlights = value;
        } else if (key == "shadows") {
            settings.tone.shadows = value;
        } else if (key == "whites") {
            settings.tone.whites = value;
        } else {
            settings.tone.blacks = value;
        }
    };
    for (const Row& row : rows) {
        INFO(row.key << " " << row.global << " + " << row.local);
        DevelopSettings globalSettings = under("standard");
        set(globalSettings, row.key, row.global);
        DevelopSettings summedSettings = under("standard");
        set(summedSettings, row.key, row.global + row.local);
        LocalDeltas deltas;
        deltas.*(findLocalDescriptor(row.key)->member) = row.local;
        LocalAdjustment adjustment;
        adjustment.shape = everywhere;
        adjustment.deltas = deltas;
        const DevelopState masked =
            withLocalAdjustmentAdded(DevelopState{globalSettings}, std::move(adjustment));
        CHECK(largestDifference(develop(source, masked, LensCorrection{}),
                                develop(source, DevelopState{summedSettings}, LensCorrection{})) <=
              2e-6F);
    }
}

TEST_CASE("The white-balance picker reads the same light under both looks", "[baselook][picker]") {
    const ImageBuffer source = loadImage(test::fixture("linear-32x24-skewed.dng"));
    const ColourTemperature linear =
        neutralTemperatureAt(source, DevelopState{under("linear")}, 0.5, 0.5);
    const ColourTemperature standard =
        neutralTemperatureAt(source, DevelopState{under("standard")}, 0.5, 0.5);
    CHECK(standard.kelvin == linear.kelvin);
    CHECK(standard.tint == linear.tint);
}

TEST_CASE("The look is part of a developed thumbnail's key", "[baselook][cache]") {
    const test::TempDir folder;
    const auto file = folder.file("a.dng");
    std::filesystem::copy_file(test::fixture("linear-32x24-neutral.dng"), file);
    DevelopState linear;
    DevelopState standard;
    standard.settings.tone.baseLook = {"standard"};
    const auto first = arraw::app::ThumbnailCache::developedKey(file, linear);
    const auto second = arraw::app::ThumbnailCache::developedKey(file, standard);
    REQUIRE(first);
    REQUIRE(second);
    CHECK(*first != *second);
}

TEST_CASE("A look change shares the plan before Pointwise and differs at it", "[baselook][plan]") {
    const ProcessingPlan linear = planFor(cameraEncoding, DevelopState{under("linear")});
    const ProcessingPlan standard = planFor(cameraEncoding, DevelopState{under("standard")});
    CHECK(prefixMatches(standard, linear, Stage::Spots));
    CHECK_FALSE(prefixMatches(standard, linear, Stage::Pointwise));
}
