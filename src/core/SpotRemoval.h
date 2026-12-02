#pragma once

#include <DevelopState.h>
#include <ImageBuffer.h>
#include <LensCorrection.h>
#include <LocalAdjustments.h>
#include <Spots.h>

#include <vector>

/// @file
/// The Spots pass of ADR 058, section 4, and the amendment of plan step 2: it replaces discs of the
/// corrected frame with copies of other discs, one spot after another.

namespace arraw {

/// @brief Width of the ring a healed spot matches tone over, in radii: pixel centres from 1 to
/// 1 + this many radii from the centre (ADR 058, amendment of plan step 2).
inline constexpr float spotRingWidth = 0.5F;

/// @brief One spot resolved into the corrected frame: what the Spots pass reads (ADR 058, section
/// 3).
struct ResolvedSpot {
    CorrectedPoint destination{0.5F, 0.5F}; ///< Centre of the disc to repair, normalised per axis.
    CorrectedPoint source{0.5F, 0.5F};      ///< Centre of the disc to copy, normalised per axis.
    float radius = defaultSpotRadius;       ///< Radius of both discs, in long-edge units.
    float feather = defaultSpotFeather;     ///< Softness of the edge, 0 to 1.
    SpotMode mode = SpotMode::Heal;         ///< Way of filling the disc.

    friend bool operator==(const ResolvedSpot&, const ResolvedSpot&) = default;
};

/// @brief The spots block of a plan: the resolved spots, in list order. No pixels, so equal for
/// every pyramid level and decode size. Empty is the default block, and the pass does not run.
struct SpotsPlan {
    std::vector<ResolvedSpot> spots; ///< Spots, in the order they are applied.

    /// @brief Tells whether the pass has anything to do.
    [[nodiscard]] bool active() const noexcept {
        return !spots.empty();
    }

    friend bool operator==(const SpotsPlan&, const SpotsPlan&) = default;
};

/// @brief Gives the weight of a spot's fill at a distance from its centre.
/// @param distance Distance over the radius, at least 0.
/// @param feather 0 to 1.
/// @return 0 at a distance of 1 or more. For feather 0: 1 below a distance of 1. Otherwise
/// `1 - smoothstep(1 - feather, 1, distance)`.
[[nodiscard]] float spotWeight(float distance, float feather) noexcept;

/// @brief Resolves a state's spots into the corrected frame (ADR 058, section 3).
///
/// Each destination and source goes through ::arraw::correctedFrom with the brush's frame
/// (::arraw::brushFrameOf: distortion, centre, aspect and fill; vignetting and lateral CA move
/// nothing). With no distortion a position is copied as it is; where the map fails the position
/// is kept unmapped, as a brush dab's is. Radius, feather and mode are copied; the order is kept.
/// No size is read, so every pyramid level and decode size shares the block.
[[nodiscard]] SpotsPlan spotsPlanFor(const DevelopState& state, const LensCorrection& lens);

/// @brief Gives the relative cost of each loop ::arraw::applySpots runs, in the order it runs them.
///
/// Nanoseconds on a release build at 24 MP, so the sum is also the pass's share of a render
/// (ADR 042). For each spot whose disc meets the frame: for Heal, the ring loop, then the disc
/// loop. Empty for an empty plan.
/// @throws std::invalid_argument for a spot ::arraw::applySpots refuses.
[[nodiscard]] std::vector<double> spotLoopWeights(const SpotsPlan& plan, ImageSize size);

/// @brief Removes spots from an image, in list order (ADR 058, section 4).
///
/// Positions are normalised per axis (u times width, v times height) and the radius is in units of
/// the long edge; pixel centres sit at half-integers. Each destination pixel inside the radius
/// becomes the blend, by ::arraw::spotWeight, of itself and the bilinear sample of the source at
/// the same offset. A source off the frame reads the edge pixel; a destination pixel off the frame
/// is skipped. Heal adds to the sample the mean colour difference between destination and source
/// over a paired ring (pixel centres from 1 to 1 + ::arraw::spotRingWidth radii), counting only
/// offsets whose destination is in the frame and whose source needs no clamping; with none it
/// adds 0 and acts as a clone. Alpha is blended like colour, without an offset. Within one spot
/// every pixel reads the image as it was before that spot; each spot reads the output of the ones
/// before it. Results are not clamped. The bits do not depend on the number of row bands.
/// Reports as ::arraw::ProgressStep::Spots, one unit per loop (::arraw::spotLoopWeights).
/// @param image Float pixels in the working format, in the corrected frame. Taken by value: the
/// pass writes into it, so a caller moves an image it owns or passes `clone()`.
/// @param plan Spots to apply; an empty plan returns @p image untouched.
/// @return @p image with the spots applied. Encoding, orientation, pixel scale and decode
/// options are kept.
/// @throws std::invalid_argument if @p image is not in the working format, or a spot has a number
/// that is not finite, a radius of 0 or less, a feather outside 0 to 1, or an unknown mode.
/// @throws ::arraw::Cancelled if the observed operation is cancelled.
[[nodiscard]] ImageBuffer applySpots(ImageBuffer image, const SpotsPlan& plan);

} // namespace arraw
