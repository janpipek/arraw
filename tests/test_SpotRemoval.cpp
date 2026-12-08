#include "ProgressScope.h"
#include "SpotRemoval.h"
#include "support/RowBandLimit.h"

#include <ImageBuffer.h>
#include <ImagePyramid.h>
#include <Progress.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <utility>
#include <vector>

using namespace arraw;

namespace {

using Pixel = std::array<float, 4>;

ImageBuffer filled(int width, int height, const std::function<Pixel(double, double)>& colour) {
    ImageBuffer image(
        ImageSize{static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)},
        workingFormat, workingEncoding);
    const auto samples = image.samples<float>();
    const std::size_t stride = image.rowStride() / sizeof(float);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const Pixel p = colour((x + 0.5) / width, (y + 0.5) / height);
            std::ranges::copy(p, samples.begin() +
                                     static_cast<std::ptrdiff_t>((y * stride) + (4 * x)));
        }
    }
    return image;
}

const float* pixelAt(const ImageBuffer& image, int x, int y) {
    return image.samples<float>().data() +
           (static_cast<std::size_t>(y) * image.rowStride() / sizeof(float)) +
           (4U * static_cast<unsigned>(x));
}

ImageBuffer scene(int width, int height) {
    const double longEdge = std::max(width, height);
    return filled(width, height, [&](double u, double v) {
        const double pi = std::numbers::pi;
        double r = 0.2 + (0.5 * u) + (0.05 * std::sin(6 * pi * u) * std::cos(4 * pi * v));
        double g = 0.3 + (0.3 * v) + (0.05 * std::sin(8 * pi * v));
        double b = 0.25 + (0.2 * u * v);
        const double dx = (u - 0.3) * width;
        const double dy = (v - 0.4) * height;
        const double k =
            1.0 - (0.6 * std::exp(-((dx * dx) + (dy * dy)) / (2.0 * std::pow(0.01 * longEdge, 2))));
        r *= k;
        g *= k;
        b *= k;
        return Pixel{static_cast<float>(r), static_cast<float>(g), static_cast<float>(b), 1.0F};
    });
}

ImageBuffer gradient(int width, int height) {
    return filled(width, height, [](double u, double v) {
        return Pixel{static_cast<float>(0.1 + (0.8 * u)),
                     static_cast<float>(0.2 + (0.4 * u) + (0.2 * v)),
                     static_cast<float>(0.5 - (0.3 * v)), 1.0F};
    });
}

float maxRgbDifference(const ImageBuffer& a, const ImageBuffer& b) {
    REQUIRE(a.size().width == b.size().width);
    REQUIRE(a.size().height == b.size().height);
    float worst = 0.0F;
    for (std::uint32_t y = 0; y < a.size().height; ++y) {
        for (std::uint32_t x = 0; x < a.size().width; ++x) {
            for (int c = 0; c < 3; ++c) {
                worst = std::max(worst,
                                 std::abs(pixelAt(a, static_cast<int>(x), static_cast<int>(y))[c] -
                                          pixelAt(b, static_cast<int>(x), static_cast<int>(y))[c]));
            }
        }
    }
    return worst;
}

bool sameBytes(const ImageBuffer& a, const ImageBuffer& b) {
    return std::ranges::equal(a.bytes(), b.bytes());
}

bool sameBits(const float* a, const float* b) {
    return std::equal(a, a + 4, b, [](float p, float q) {
        return std::bit_cast<std::uint32_t>(p) == std::bit_cast<std::uint32_t>(q);
    });
}

ResolvedSpot spotOf(CorrectedPoint destination, CorrectedPoint source, float radius, float feather,
                    SpotMode mode) {
    ResolvedSpot spot;
    spot.destination = destination;
    spot.source = source;
    spot.radius = radius;
    spot.feather = feather;
    spot.mode = mode;
    return spot;
}

SpotsPlan planOf(std::vector<ResolvedSpot> spots) {
    return SpotsPlan{std::move(spots)};
}

/// Distance in radii from the destination, as the spec defines it.
double distanceOf(int x, int y, int width, int height, CorrectedPoint centre, float radius) {
    const double cx = static_cast<double>(centre.u) * width;
    const double cy = static_cast<double>(centre.v) * height;
    const double r = static_cast<double>(radius) * std::max(width, height);
    return std::hypot(x + 0.5 - cx, y + 0.5 - cy) / r;
}

SpotsPlan twoSpotPlan() {
    return planOf({spotOf({0.5F, 0.5F}, {0.7F, 0.5F}, 0.1F, 0.5F, SpotMode::Heal),
                   spotOf({0.3F, 0.3F}, {0.3F, 0.6F}, 0.1F, 0.5F, SpotMode::Clone)});
}

} // namespace

TEST_CASE("An empty plan returns the image untouched", "[spots][removal]") {
    ImageBuffer image = scene(64, 48);
    image.setPixelScale(2.0);
    const float* before = image.samples<float>().data();
    const ImageBuffer out = applySpots(std::move(image), SpotsPlan{});
    REQUIRE(out.samples<float>().data() == before);
    REQUIRE(out.size().width == 64);
    REQUIRE(out.size().height == 48);
    REQUIRE(out.pixelScale() == 2.0);
    REQUIRE(out.format() == workingFormat);
}

TEST_CASE("A spot whose source is its destination changes nothing", "[spots][removal]") {
    const ImageBuffer input = scene(256, 192);
    for (const SpotMode mode : {SpotMode::Clone, SpotMode::Heal}) {
        const auto out = applySpots(
            input.clone(), planOf({spotOf({0.4F, 0.6F}, {0.4F, 0.6F}, 0.05F, 0.5F, mode)}));
        REQUIRE(sameBytes(out, input));
    }
}

TEST_CASE("Feather weights", "[spots][removal]") {
    REQUIRE(spotWeight(0.0F, 0.5F) == 1.0F);
    REQUIRE(spotWeight(0.5F, 0.5F) == 1.0F);
    REQUIRE(spotWeight(0.75F, 0.5F) == 0.5F);
    REQUIRE(spotWeight(1.0F, 0.5F) == 0.0F);
    REQUIRE(spotWeight(1.2F, 0.5F) == 0.0F);
    REQUIRE(spotWeight(0.5F, 1.0F) == 0.5F);
    REQUIRE(spotWeight(0.999F, 0.0F) == 1.0F);
    REQUIRE(spotWeight(1.0F, 0.0F) == 0.0F);

    for (const float feather : {0.0F, 0.3F, 0.5F, 1.0F}) {
        float previous = spotWeight(0.0F, feather);
        for (int i = 1; i <= 120; ++i) {
            const float w = spotWeight(static_cast<float>(i) * 0.01F, feather);
            REQUIRE(w <= previous);
            previous = w;
        }
    }

    const int width = 256;
    const int height = 128;
    const ImageBuffer input = filled(width, height, [](double u, double) {
        const float v = u < 0.5 ? 0.0F : 1.0F;
        return Pixel{v, v, v, 1.0F};
    });
    for (const float feather : {0.0F, 0.5F, 1.0F}) {
        INFO("feather " << feather);
        const ImageBuffer out = applySpots(
            input.clone(),
            planOf({spotOf({0.25F, 0.5F}, {0.75F, 0.5F}, 0.1F, feather, SpotMode::Clone)}));
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const double d = distanceOf(x, y, width, height, {0.25F, 0.5F}, 0.1F);
                const float* p = pixelAt(out, x, y);
                if (x < 128 && d >= 1.0) {
                    REQUIRE(p[0] == 0.0F);
                    REQUIRE(p[1] == 0.0F);
                    REQUIRE(p[2] == 0.0F);
                } else if (x < 128) {
                    const float w = spotWeight(static_cast<float>(d), feather);
                    for (int c = 0; c < 3; ++c) {
                        REQUIRE(std::abs(p[c] - w) <= 1e-6F);
                    }
                }
                REQUIRE(p[3] == 1.0F);
            }
        }
    }
}

TEST_CASE(
    "Clone copies the source exactly at a whole-pixel offset and reads the image before the spot",
    "[spots][removal]") {
    const int width = 256;
    const int height = 128;
    const ImageBuffer input = filled(width, height, [&](double u, double v) {
        const int x = static_cast<int>(u * width);
        const int y = static_cast<int>(v * height);
        const auto r = static_cast<float>(x + (y * width)) / static_cast<float>(width * height);
        return Pixel{r, 1.0F - r, 0.5F * r, 1.0F};
    });
    for (const auto& [sourceU, shift] :
         {std::pair{96.0F / 256.0F, 32}, std::pair{72.0F / 256.0F, 8}}) {
        INFO("shift " << shift);
        const ImageBuffer out = applySpots(
            input.clone(),
            planOf({spotOf({64.0F / 256.0F, 0.5F}, {sourceU, 0.5F}, 0.1F, 0.0F, SpotMode::Clone)}));
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const bool inside =
                    distanceOf(x, y, width, height, {64.0F / 256.0F, 0.5F}, 0.1F) < 1.0;
                REQUIRE(sameBits(pixelAt(out, x, y), pixelAt(input, inside ? x + shift : x, y)));
            }
        }
    }
}

TEST_CASE("A half-pixel offset samples between pixels", "[spots][removal]") {
    const int width = 256;
    const int height = 128;
    const ImageBuffer input = filled(width, height, [&](double u, double) {
        const auto v = static_cast<float>(0.01 * std::floor(u * width));
        return Pixel{v, v, v, 1.0F};
    });
    const ImageBuffer out =
        applySpots(input.clone(), planOf({spotOf({0.25F, 0.5F}, {0.25F + (1.0F / 512.0F), 0.5F},
                                                 0.05F, 0.0F, SpotMode::Clone)}));
    int inside = 0;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (distanceOf(x, y, width, height, {0.25F, 0.5F}, 0.05F) < 1.0) {
                ++inside;
                REQUIRE(std::abs(pixelAt(out, x, y)[0] -
                                 (0.01F * (static_cast<float>(x) + 0.5F))) <= 1e-5F);
            }
        }
    }
    REQUIRE(inside > 100);
}

TEST_CASE("Heal removes a tone step across a gradient", "[spots][removal]") {
    const int width = 512;
    const int height = 384;
    const ImageBuffer clean = gradient(width, height);
    ImageBuffer dusty = gradient(width, height);
    const double r = 0.04 * width;
    {
        const auto samples = dusty.samples<float>();
        const std::size_t stride = dusty.rowStride() / sizeof(float);
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                if (std::hypot(x + 0.5 - (0.4 * width), y + 0.5 - (0.5 * height)) <= 0.4 * r) {
                    for (int c = 0; c < 3; ++c) {
                        samples[(y * stride) + (4 * x) + c] *= 0.3F;
                    }
                }
            }
        }
    }
    const float step = maxRgbDifference(dusty, clean);
    REQUIRE(step > 0.05F);
    const auto heal = planOf({spotOf({0.4F, 0.5F}, {0.5F, 0.45F}, 0.04F, 0.5F, SpotMode::Heal)});
    const auto cloneSpot =
        planOf({spotOf({0.4F, 0.5F}, {0.5F, 0.45F}, 0.04F, 0.5F, SpotMode::Clone)});
    REQUIRE(maxRgbDifference(applySpots(dusty.clone(), heal), clean) <= 1e-5F);

    const ImageBuffer cloned = applySpots(dusty.clone(), cloneSpot);
    float worst = 0.0F;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (distanceOf(x, y, width, height, {0.4F, 0.5F}, 0.04F) < 1.0) {
                for (int c = 0; c < 3; ++c) {
                    worst = std::max(worst,
                                     std::abs(pixelAt(cloned, x, y)[c] - pixelAt(clean, x, y)[c]));
                }
            }
        }
    }
    REQUIRE(worst >= 0.05F);
}

TEST_CASE("Heal stays exact where its ring leaves the frame", "[spots][removal]") {
    const ImageBuffer input = gradient(512, 384);
    const ImageBuffer out = applySpots(
        input.clone(), planOf({spotOf({0.02F, 0.5F}, {0.3F, 0.5F}, 0.05F, 0.5F, SpotMode::Heal)}));
    REQUIRE(maxRgbDifference(out, input) <= 1e-5F);
}

TEST_CASE("Heal with no usable ring is a clone", "[spots][removal]") {
    const ImageBuffer input = scene(256, 192);
    const auto healed = applySpots(
        input.clone(), planOf({spotOf({0.0F, 0.0F}, {1.0F, 1.0F}, 0.05F, 0.5F, SpotMode::Heal)}));
    const auto cloned = applySpots(
        input.clone(), planOf({spotOf({0.0F, 0.0F}, {1.0F, 1.0F}, 0.05F, 0.5F, SpotMode::Clone)}));
    REQUIRE(sameBytes(healed, cloned));
    REQUIRE_FALSE(sameBits(pixelAt(healed, 0, 0), pixelAt(input, 0, 0)));
}

TEST_CASE("A later spot clones the patch an earlier one made, and order matters",
          "[spots][removal]") {
    const int width = 256;
    const int height = 192;
    const double r = 0.05 * width;
    const ImageBuffer input = filled(width, height, [&](double u, double v) {
        const bool bright = std::hypot((u - 0.3) * width, (v - 0.5) * height) <= 0.3 * r;
        const float c = bright ? 0.9F : 0.2F;
        return Pixel{c, c, c, 1.0F};
    });
    const auto first = spotOf({0.3F, 0.5F}, {0.6F, 0.5F}, 0.05F, 0.0F, SpotMode::Clone);
    const auto second = spotOf({0.3F, 0.2F}, {0.3F, 0.5F}, 0.05F, 0.0F, SpotMode::Clone);

    const ImageBuffer forward = applySpots(input.clone(), planOf({first, second}));
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            if (distanceOf(x, y, width, height, {0.3F, 0.2F}, 0.05F) < 1.0) {
                REQUIRE(std::abs(pixelAt(forward, x, y)[0] - 0.2F) <= 1e-6F);
            }
        }
    }
    const ImageBuffer backward = applySpots(input.clone(), planOf({second, first}));
    REQUIRE(std::abs(pixelAt(backward, static_cast<int>(0.3 * width),
                             static_cast<int>(0.2 * height))[0] -
                     0.9F) <= 1e-6F);
}

TEST_CASE("Spots at the frame edges", "[spots][removal]") {
    SECTION("a corner spot leaves the rest alone") {
        const ImageBuffer input = scene(256, 192);
        const ImageBuffer out =
            applySpots(input.clone(),
                       planOf({spotOf({0.0F, 0.0F}, {0.5F, 0.5F}, 0.05F, 0.5F, SpotMode::Clone)}));
        for (int y = 0; y < 192; ++y) {
            for (int x = 0; x < 256; ++x) {
                if (distanceOf(x, y, 256, 192, {0.0F, 0.0F}, 0.05F) >= 1.0) {
                    REQUIRE(sameBits(pixelAt(out, x, y), pixelAt(input, x, y)));
                }
            }
        }
    }
    SECTION("a source off the frame reads the edge pixel") {
        const int width = 256;
        const int height = 128;
        const ImageBuffer input = filled(width, height, [&](double u, double) {
            const float c = u < 1.0 / width ? 0.7F : 0.1F;
            return Pixel{c, c, c, 1.0F};
        });
        const ImageBuffer out =
            applySpots(input.clone(),
                       planOf({spotOf({0.5F, 0.5F}, {0.0F, 0.5F}, 0.1F, 0.0F, SpotMode::Clone)}));
        const double ox = -0.5 * width;
        int low = 0;
        int high = 0;
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                if (distanceOf(x, y, width, height, {0.5F, 0.5F}, 0.1F) >= 1.0) {
                    continue;
                }
                const double sx = x + ox;
                if (sx <= 0.0) {
                    ++low;
                    REQUIRE(std::abs(pixelAt(out, x, y)[0] - 0.7F) <= 1e-6F);
                } else if (sx >= 1.0) {
                    ++high;
                    REQUIRE(std::abs(pixelAt(out, x, y)[0] - 0.1F) <= 1e-6F);
                }
            }
        }
        REQUIRE(low > 0);
        REQUIRE(high > 0);
    }
    SECTION("a destination off the frame does nothing") {
        const ImageBuffer input = scene(256, 192);
        const ImageBuffer out =
            applySpots(input.clone(),
                       planOf({spotOf({-0.5F, 0.5F}, {0.5F, 0.5F}, 0.05F, 0.5F, SpotMode::Clone)}));
        REQUIRE(sameBytes(out, input));
    }
}

TEST_CASE("A quarter-size render clones the same content as the export",
          "[spots][removal][scale]") {
    const auto plan = planOf({spotOf({0.3F, 0.4F}, {0.38F, 0.43F}, 0.03F, 0.5F, SpotMode::Heal),
                              spotOf({0.33F, 0.4F}, {0.5F, 0.6F}, 0.03F, 0.5F, SpotMode::Clone)});
    const ImageBuffer full = scene(512, 384);
    const ImageBuffer quarter = halved(halved(full));
    REQUIRE(quarter.size().width == 128);
    const ImageBuffer fromFull = halved(halved(applySpots(full.clone(), plan)));
    const ImageBuffer fromQuarter = applySpots(quarter.clone(), plan);
    REQUIRE(maxRgbDifference(fromFull, fromQuarter) <= 0.01F);

    const float* before = pixelAt(quarter, 38, 38);
    const float* after = pixelAt(fromQuarter, 38, 38);
    float change = 0.0F;
    for (int c = 0; c < 3; ++c) {
        change = std::max(change, std::abs(before[c] - after[c]));
    }
    REQUIRE(change > 0.1F);
}

TEST_CASE("The bits do not depend on the number of row bands", "[spots][removal]") {
    const ImageBuffer input = scene(2000, 1500);
    const ImageBuffer banded = applySpots(input.clone(), twoSpotPlan());
    const test::ScopedRowBandLimit limit(1);
    const ImageBuffer single = applySpots(input.clone(), twoSpotPlan());
    REQUIRE(sameBytes(banded, single));
}

TEST_CASE("Bad plans are refused", "[spots][removal]") {
    const auto good = spotOf({0.5F, 0.5F}, {0.6F, 0.5F}, 0.05F, 0.5F, SpotMode::Heal);
    REQUIRE_THROWS_AS(
        applySpots(ImageBuffer(ImageSize{8, 8}, PixelFormat::RgbaU16, workingEncoding),
                   planOf({good})),
        std::invalid_argument);
    const float nan = std::nanf("");
    std::vector<ResolvedSpot> bad(6, good);
    bad[0].radius = 0.0F;
    bad[1].radius = nan;
    bad[2].feather = 1.5F;
    bad[3].feather = -0.1F;
    bad[4].destination.u = nan;
    bad[5].mode = static_cast<SpotMode>(7);
    for (const ResolvedSpot& spot : bad) {
        REQUIRE_THROWS_AS(applySpots(scene(32, 32), planOf({spot})), std::invalid_argument);
    }
    auto far = good;
    far.destination.u = 2.0F;
    REQUIRE_NOTHROW(applySpots(scene(32, 32), planOf({far})));
}

TEST_CASE("An observed pass reports and can be cancelled", "[spots][removal][progress]") {
    const ImageBuffer input = scene(400, 300);
    detail::StepWeights weights{};
    weights[static_cast<std::size_t>(ProgressStep::Spots)] = 1.0;
    const auto plan = planOf({spotOf({0.5F, 0.5F}, {0.7F, 0.5F}, 0.1F, 0.5F, SpotMode::Heal),
                              spotOf({0.3F, 0.3F}, {0.3F, 0.6F}, 0.1F, 0.5F, SpotMode::Clone)});
    {
        std::vector<Progress> reports;
        ProgressChannel channel([&](const Progress& report) { reports.push_back(report); });
        {
            // The pass opens its own step.
            detail::ProgressRoot root(&channel, weights, ProgressStep::Spots);
            static_cast<void>(applySpots(input.clone(), plan));
        }
        REQUIRE_FALSE(reports.empty());
        CHECK(std::ranges::all_of(
            reports, [](const Progress& report) { return report.step == ProgressStep::Spots; }));
        CHECK(std::ranges::is_sorted(reports, {}, &Progress::fraction));
    }
    {
        bool inside = false;
        ProgressChannel channel([&](const Progress&) {
            if (inside) {
                channel.cancel();
            }
        });
        const auto run = [&] {
            detail::ProgressRoot root(&channel, weights, ProgressStep::Spots);
            inside = true;
            static_cast<void>(applySpots(input.clone(), plan));
        };
        REQUIRE_THROWS_AS(run(), Cancelled);
    }
}

TEST_CASE("The loop weights are one unit per loop the pass runs", "[spots][removal][progress]") {
    const ImageSize size{400, 300};
    CHECK(spotLoopWeights(SpotsPlan{}, size).empty());

    const auto heal = spotOf({0.5F, 0.5F}, {0.7F, 0.5F}, 0.05F, 0.5F, SpotMode::Heal);
    const auto clone = spotOf({0.3F, 0.3F}, {0.3F, 0.6F}, 0.05F, 0.5F, SpotMode::Clone);
    const auto healed = spotLoopWeights(planOf({heal}), size);
    REQUIRE(healed.size() == 2);
    // The ring is run first and has the larger box, at the lower cost per pixel.
    CHECK(healed[0] > 0.0);
    CHECK(healed[1] > 0.0);
    CHECK(spotLoopWeights(planOf({clone}), size).size() == 1);
    CHECK(spotLoopWeights(planOf({heal, clone, heal}), size).size() == 5);

    // A disc that misses the frame is no loop.
    const auto away = spotOf({-0.5F, 0.5F}, {0.5F, 0.5F}, 0.05F, 0.5F, SpotMode::Heal);
    CHECK(spotLoopWeights(planOf({away}), size).empty());

    auto broken = clone;
    broken.radius = std::numeric_limits<float>::quiet_NaN();
    CHECK_THROWS_AS(spotLoopWeights(planOf({broken}), size), std::invalid_argument);
}
