#include "SpotRemoval.h"

#include "LocalPlan.h"
#include "ProgressScope.h"
#include "RowBands.h"
#include "TimingTrace.h"
#include "TonePlan.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace arraw {

namespace {

/// @brief Pixels of the image being worked on.
struct Frame {
    float* pixels;      ///< First pixel.
    std::size_t stride; ///< Floats per row.
    int width;          ///< Pixels per row.
    int height;         ///< Rows.
};

/// @brief One spot in pixel units.
struct PixelSpot {
    double cx;     ///< Destination centre across.
    double cy;     ///< Destination centre down.
    double ox;     ///< Offset to the source across.
    double oy;     ///< Offset to the source down.
    double radius; ///< Radius in pixels.
    float feather; ///< Softness of the edge.
    SpotMode mode; ///< Way of filling.
};

/// @brief Range of pixels, right and bottom exclusive.
struct Box {
    int left;   ///< First column.
    int top;    ///< First row.
    int right;  ///< Column after the last.
    int bottom; ///< Row after the last.

    [[nodiscard]] bool empty() const noexcept {
        return left >= right || top >= bottom;
    }
    [[nodiscard]] int width() const noexcept {
        return right - left;
    }
    [[nodiscard]] int height() const noexcept {
        return bottom - top;
    }
};

/// @brief Partial sums of one row of the heal ring.
struct RowSums {
    std::array<double, 3> destination{}; ///< Sum of destination colours.
    std::array<double, 3> source{};      ///< Sum of source colours.
    std::uint64_t count = 0;             ///< Offsets counted.
};

/// @brief Throws unless a spot's number is finite.
void requireFinite(float value, const char* field) {
    if (!std::isfinite(value)) {
        throw std::invalid_argument(std::string("spot ") + field + " is not finite");
    }
}

/// @brief Throws unless a resolved spot can be applied.
void validate(const ResolvedSpot& spot) {
    requireFinite(spot.destination.u, "destination.u");
    requireFinite(spot.destination.v, "destination.v");
    requireFinite(spot.source.u, "source.u");
    requireFinite(spot.source.v, "source.v");
    requireFinite(spot.radius, "radius");
    requireFinite(spot.feather, "feather");
    if (spot.radius <= 0.0F) {
        throw std::invalid_argument("spot radius must be positive");
    }
    if (spot.feather < 0.0F || spot.feather > 1.0F) {
        throw std::invalid_argument("spot feather must be within 0 to 1");
    }
    if (spot.mode != SpotMode::Clone && spot.mode != SpotMode::Heal) {
        throw std::invalid_argument("spot mode is unknown");
    }
}

/// @brief Gives the box a distance around a spot's centre covers, clipped to the frame.
[[nodiscard]] Box boxAround(const PixelSpot& spot, double reach, int width, int height) {
    const auto low = [](double centre, double r, int size) {
        return static_cast<int>(std::clamp(std::floor(centre - r), 0.0, static_cast<double>(size)));
    };
    const auto high = [](double centre, double r, int size) {
        return static_cast<int>(std::clamp(std::ceil(centre + r), 0.0, static_cast<double>(size)));
    };
    return {low(spot.cx, reach, width), low(spot.cy, reach, height), high(spot.cx, reach, width),
            high(spot.cy, reach, height)};
}

/// Cost of the loops, measured on a release build of 6000x4000 RgbaF32 with 32 spots per radius on
/// the 12-thread container, with single-band boxes (radius 0.005 and 0.02). Larger spots run on
/// several bands, so they are over-weighted, which only skews the bar inside this step.
constexpr double spotLoopOverhead = 5000.0; ///< Nanoseconds per loop.
constexpr double spotDiscCost = 29.0;       ///< Nanoseconds per pixel of the disc's box.
constexpr double spotRingCost = 11.0;       ///< Nanoseconds per pixel of the ring's box.

/// @brief Gives the box of a spot's disc, clipped to the frame.
[[nodiscard]] Box discBox(const PixelSpot& spot, const Frame& frame) {
    return boxAround(spot, spot.radius, frame.width, frame.height);
}

/// @brief Gives the box of a spot's heal ring, clipped to the frame.
[[nodiscard]] Box ringBox(const PixelSpot& spot, const Frame& frame) {
    return boxAround(spot, spot.radius * (1.0 + spotRingWidth), frame.width, frame.height);
}

/// @brief Converts the resolved spots to pixel units for an image of a size.
[[nodiscard]] std::vector<PixelSpot> pixelSpotsOf(const SpotsPlan& plan, ImageSize size) {
    const double longEdge = std::max(size.width, size.height);
    std::vector<PixelSpot> spots;
    spots.reserve(plan.spots.size());
    for (const ResolvedSpot& spot : plan.spots) {
        const double cx = static_cast<double>(spot.destination.u) * size.width;
        const double cy = static_cast<double>(spot.destination.v) * size.height;
        spots.push_back({cx, cy, (static_cast<double>(spot.source.u) * size.width) - cx,
                         (static_cast<double>(spot.source.v) * size.height) - cy,
                         static_cast<double>(spot.radius) * longEdge, spot.feather, spot.mode});
    }
    return spots;
}

/// @brief Gives the weight of each loop that will run, in run order.
[[nodiscard]] std::vector<double> loopWeightsOf(const std::vector<PixelSpot>& spots,
                                                const Frame& frame) {
    std::vector<double> weights;
    for (const PixelSpot& spot : spots) {
        const Box box = discBox(spot, frame);
        if (box.empty()) {
            continue;
        }
        if (spot.mode == SpotMode::Heal) {
            const Box ring = ringBox(spot, frame);
            weights.push_back(spotLoopOverhead + (spotRingCost * ring.width() * ring.height()));
        }
        weights.push_back(spotLoopOverhead + (spotDiscCost * box.width() * box.height()));
    }
    return weights;
}

/// @brief Reads the frame at a fractional position, bilinear and clamped to the edge.
void sampleBilinear(const Frame& frame, double fx, double fy, float out[4]) {
    fx = std::clamp(fx, -1.0, static_cast<double>(frame.width));
    fy = std::clamp(fy, -1.0, static_cast<double>(frame.height));
    const double flooredX = std::floor(fx);
    const double flooredY = std::floor(fy);
    const auto tx = static_cast<float>(fx - flooredX);
    const auto ty = static_cast<float>(fy - flooredY);
    const int x0 = std::clamp(static_cast<int>(flooredX), 0, frame.width - 1);
    const int x1 = std::clamp(static_cast<int>(flooredX) + 1, 0, frame.width - 1);
    const int y0 = std::clamp(static_cast<int>(flooredY), 0, frame.height - 1);
    const int y1 = std::clamp(static_cast<int>(flooredY) + 1, 0, frame.height - 1);
    const float* a = frame.pixels + (static_cast<std::size_t>(y0) * frame.stride) + (4U * x0);
    const float* b = frame.pixels + (static_cast<std::size_t>(y0) * frame.stride) + (4U * x1);
    const float* c = frame.pixels + (static_cast<std::size_t>(y1) * frame.stride) + (4U * x0);
    const float* d = frame.pixels + (static_cast<std::size_t>(y1) * frame.stride) + (4U * x1);
    for (int ch = 0; ch < 4; ++ch) {
        const float top = ((1.0F - tx) * a[ch]) + (tx * b[ch]);
        const float bottom = ((1.0F - tx) * c[ch]) + (tx * d[ch]);
        out[ch] = ((1.0F - ty) * top) + (ty * bottom);
    }
}

/// @brief Gives the distance of a pixel's centre from a spot's centre, in radii.
[[nodiscard]] double distanceInRadii(const PixelSpot& spot, int x, int y) {
    const double dx = x + 0.5 - spot.cx;
    const double dy = y + 0.5 - spot.cy;
    return std::sqrt((dx * dx) + (dy * dy)) / spot.radius;
}

/// @brief Gives the colour offset a healed spot adds to its source sample.
[[nodiscard]] std::array<float, 3> healOffset(const Frame& frame, const PixelSpot& spot,
                                              const Box& ring) {
    const auto rows = static_cast<std::size_t>(ring.height());
    std::vector<RowSums> sums(rows);
    detail::forEachRowBand(
        static_cast<std::uint32_t>(ring.height()), static_cast<std::uint32_t>(ring.width()),
        [&](std::uint32_t first, std::uint32_t last) {
            for (std::uint32_t row = first; row < last; ++row) {
                const int y = ring.top + static_cast<int>(row);
                RowSums& sum = sums[row];
                const double fy = y + spot.oy;
                if (fy < 0.0 || fy > frame.height - 1) {
                    continue;
                }
                for (int x = ring.left; x < ring.right; ++x) {
                    const double d = distanceInRadii(spot, x, y);
                    const double fx = x + spot.ox;
                    if (d < 1.0 || d >= 1.0 + spotRingWidth || fx < 0.0 || fx > frame.width - 1) {
                        continue;
                    }
                    float sample[4];
                    sampleBilinear(frame, fx, fy, sample);
                    const float* pixel =
                        frame.pixels + (static_cast<std::size_t>(y) * frame.stride) + (4U * x);
                    for (std::size_t c = 0; c < 3; ++c) {
                        sum.destination[c] += pixel[c];
                        sum.source[c] += sample[c];
                    }
                    ++sum.count;
                }
            }
        });
    std::array<double, 3> destination{};
    std::array<double, 3> source{};
    std::uint64_t count = 0;
    for (const RowSums& sum : sums) {
        for (std::size_t c = 0; c < 3; ++c) {
            destination[c] += sum.destination[c];
            source[c] += sum.source[c];
        }
        count += sum.count;
    }
    std::array<float, 3> offset{};
    if (count > 0) {
        for (std::size_t c = 0; c < 3; ++c) {
            offset[c] =
                static_cast<float>((destination[c] - source[c]) / static_cast<double>(count));
        }
    }
    return offset;
}

/// @brief Paints one spot into the frame.
void applySpot(Frame& frame, const PixelSpot& spot, std::vector<float>& scratch) {
    const Box box = discBox(spot, frame);
    if (box.empty()) {
        return;
    }
    std::array<float, 3> offset{};
    if (spot.mode == SpotMode::Heal) {
        offset = healOffset(frame, spot, ringBox(spot, frame));
    }
    const auto boxWidth = static_cast<std::size_t>(box.width());
    scratch.resize(boxWidth * static_cast<std::size_t>(box.height()) * 4U);
    detail::forEachRowBand(
        static_cast<std::uint32_t>(box.height()), static_cast<std::uint32_t>(box.width()),
        [&](std::uint32_t first, std::uint32_t last) {
            for (std::uint32_t row = first; row < last; ++row) {
                const int y = box.top + static_cast<int>(row);
                const float* in =
                    frame.pixels + (static_cast<std::size_t>(y) * frame.stride) + (4U * box.left);
                float* out = scratch.data() + (row * boxWidth * 4U);
                for (int x = box.left; x < box.right; ++x, in += 4, out += 4) {
                    std::copy_n(in, 4, out);
                    const double d = distanceInRadii(spot, x, y);
                    if (d >= 1.0) {
                        continue;
                    }
                    const float w = spotWeight(static_cast<float>(d), spot.feather);
                    if (w <= 0.0F) {
                        continue;
                    }
                    float sample[4];
                    sampleBilinear(frame, x + spot.ox, y + spot.oy, sample);
                    for (std::size_t c = 0; c < 3; ++c) {
                        out[c] = std::lerp(in[c], sample[c] + offset[c], w);
                    }
                    out[3] = std::lerp(in[3], sample[3], w);
                }
            }
        });
    for (int row = 0; row < box.height(); ++row) {
        std::copy_n(scratch.data() + (static_cast<std::size_t>(row) * boxWidth * 4U), boxWidth * 4U,
                    frame.pixels + (static_cast<std::size_t>(box.top + row) * frame.stride) +
                        (4U * box.left));
    }
}

} // namespace

float spotWeight(float distance, float feather) noexcept {
    if (distance >= 1.0F) {
        return 0.0F;
    }
    if (feather <= 0.0F) {
        return 1.0F;
    }
    return 1.0F - smoothstep(1.0F - feather, 1.0F, distance);
}

SpotsPlan spotsPlanFor(const DevelopState& state, const LensCorrection& lens) {
    const BrushFrame frame = brushFrameOf(lens);
    const auto mapped = [&](SensorPoint p) -> CorrectedPoint {
        if (frame) {
            if (const auto c = correctedFrom(*frame, p)) {
                return {static_cast<float>(c->u), static_cast<float>(c->v)};
            }
        }
        return {p.u, p.v};
    };
    SpotsPlan plan;
    plan.spots.reserve(state.spots.size());
    for (const Spot& spot : state.spots) {
        plan.spots.push_back(
            {mapped(spot.destination), mapped(spot.source), spot.radius, spot.feather, spot.mode});
    }
    return plan;
}

std::vector<double> spotLoopWeights(const SpotsPlan& plan, ImageSize size) {
    for (const ResolvedSpot& spot : plan.spots) {
        validate(spot);
    }
    if (plan.spots.empty() || size.width == 0 || size.height == 0) {
        return {};
    }
    const Frame frame{nullptr, 0, static_cast<int>(size.width), static_cast<int>(size.height)};
    return loopWeightsOf(pixelSpotsOf(plan, size), frame);
}

ImageBuffer applySpots(ImageBuffer image, const SpotsPlan& plan) {
    if (image.format() != workingFormat) {
        throw std::invalid_argument("applySpots needs an image in the working format");
    }
    for (const ResolvedSpot& spot : plan.spots) {
        validate(spot);
    }
    const ImageSize size = image.size();
    if (plan.spots.empty() || size.width == 0 || size.height == 0) {
        return image;
    }
    const detail::TimingSpan timing("cpu.spots");

    Frame frame{image.samples<float>().data(), image.rowStride() / sizeof(float),
                static_cast<int>(size.width), static_cast<int>(size.height)};
    const std::vector<PixelSpot> spots = pixelSpotsOf(plan, size);
    const std::vector<double> weights = loopWeightsOf(spots, frame);
    const detail::ProgressSpan progress(ProgressStep::Spots, std::span<const double>(weights));

    std::vector<float> scratch;
    for (const PixelSpot& spot : spots) {
        applySpot(frame, spot, scratch);
    }
    return image;
}

} // namespace arraw
