#pragma once

#include "ColorSpaces.h"
#include "ToneCurve.h"
#include "TransferFunctions.h"

#include <ColorEncoding.h>
#include <ToneSettings.h>

#include <algorithm>
#include <cmath>

namespace arraw {

/// @brief Perceptual coordinate the tone controls act in.
///
/// Tone shaping happens on `y^(1/2.2)` rather than on scene-linear luminance:
/// linear 0.25 is upper-midtone grey, not the dark quarter, so a control that
/// acted there would put its whole range in the highlights (ADR 010).
/// @param luminance Linear luminance, zero or above.
/// @return The same brightness, perceptually spaced.
///
/// The curve of ::arraw::transfer::encodeGamma22 in float for inputs of zero and above (it has no
/// odd extension below zero), so that the exponent is written once.
/// Mirrored by `src/gpu/shaders/develop.frag`, which must change with it.
[[nodiscard]] inline float toPerceptual(float luminance) {
    return std::pow(luminance, 1.0F / static_cast<float>(transfer::perceptualGamma));
}

/// @brief Returns a perceptual value to scene-linear luminance.
/// @param value Perceptually spaced brightness, zero or above.
/// @return The linear luminance it stands for.
///
/// The curve of ::arraw::transfer::decodeGamma22 in float for inputs of zero and above (it has no
/// odd extension below zero), so that the exponent is written once.
/// Mirrored by `src/gpu/shaders/develop.frag`, which must change with it.
[[nodiscard]] inline float toLinear(float value) {
    return std::pow(value, static_cast<float>(transfer::perceptualGamma));
}

/// @brief Middle grey in the perceptual coordinate, which Contrast pivots on.
///
/// An eighteen percent grey card, encoded: `0.18^(1/2.2)`, to the nearest
/// float, so that a contrast control leaves the value a photographer metered
/// for exactly where it was.
///
/// Mirrored by `src/gpu/shaders/develop.frag`, which must change with it.
inline constexpr float greyPivot = 0.45865646F;

/// @brief Smooth rise from zero to one between two edges.
/// @param first Edge below which the result is zero.
/// @param last Edge above which it is one.
/// @param value Where to evaluate it.
/// @return The eased fraction, never outside zero to one.
///
/// Mirrored by `src/gpu/shaders/develop.frag`, which must change with it.
[[nodiscard]] constexpr float smoothstep(float first, float last, float value) {
    const float t = std::clamp((value - first) / (last - first), 0.0F, 1.0F);
    return t * t * (3.0F - 2.0F * t);
}

/// @brief Weight of the Shadows region: zero at black, zero by the midtones.
///
/// Mirrored by `src/gpu/shaders/develop.frag`, which must change with it.
[[nodiscard]] constexpr float shadowWeight(float value) {
    return smoothstep(0.0F, 0.3F, value) * (1.0F - smoothstep(0.3F, 0.6F, value));
}

/// @brief Weight of the Highlights region, reaching a little past white.
///
/// Mirrored by `src/gpu/shaders/develop.frag`, which must change with it.
[[nodiscard]] constexpr float highlightWeight(float value) {
    return smoothstep(0.4F, 0.75F, value) * (1.0F - smoothstep(0.75F, 1.2F, value));
}

/// @brief Weight of the black end, full at black and gone by the shadows.
///
/// Mirrored by `src/gpu/shaders/develop.frag`, which must change with it.
[[nodiscard]] constexpr float blackWeight(float value) {
    return 1.0F - smoothstep(0.0F, 0.35F, value);
}

/// @brief Weight of the white end, full at white and above.
///
/// Mirrored by `src/gpu/shaders/develop.frag`, which must change with it.
[[nodiscard]] constexpr float whiteWeight(float value) {
    return smoothstep(0.6F, 1.0F, value);
}

/// @brief How far Shadows and Highlights move their region, at full setting.
///
/// In the perceptual coordinate. A smoothstep window's slope is at most
/// `1.5 / width`, so this reach perturbs the tone scale's slope by at most
/// 0.6 -- and the widest opposing pair, Shadows against Blacks, stays under
/// one, which is what keeps the scale from folding back (ADR 013).
inline constexpr float regionalReach = 0.12F;

/// @brief How far Blacks and Whites move their end, at full setting.
inline constexpr float endpointReach = 0.08F;

/// @brief Basic Tone in setting units, each finite and inside its range.
///
/// What ::arraw::toneAmountsOf makes of ::arraw::ToneSettings, and what
/// ::arraw::resolveTone resolves into a ::arraw::TonePlan.
struct ToneAmounts {
    float exposure = 0.0F;   ///< Exposure, in stops.
    float contrast = 0.0F;   ///< Contrast, minus a hundred to a hundred.
    float highlights = 0.0F; ///< Highlights, minus a hundred to a hundred.
    float shadows = 0.0F;    ///< Shadows, minus a hundred to a hundred.
    float whites = 0.0F;     ///< Whites, minus a hundred to a hundred.
    float blacks = 0.0F;     ///< Blacks, minus a hundred to a hundred.
};

/// @brief Exposure and Basic Tone, resolved: the coefficients the chain applies.
///
/// Not the shoulder, which stays global and comes after the curve input tap
/// (ADR 044).
struct TonePlan {
    /// @brief Linear gain that the Exposure setting asks for.
    float exposureGain = 1.0F;

    /// @brief Whether any tone control asks for the scale to be shaped.
    ///
    /// Nothing set resolves to `false`, and the chain skips the crossing into
    /// the perceptual coordinate and back -- which costs two powers, and would
    /// return a value a hair away from the one it was given. A setting that is
    /// off falls out in the plan rather than as a test inside the loop
    /// (ADR 011).
    bool shapesTone = false;

    /// @brief Exponent the tone scale is raised to about middle grey.
    ///
    /// The Contrast setting resolved into the perceptual slope at the pivot.
    /// One leaves the tone scale alone.
    float contrastSlope = 1.0F;

    /// @brief The perceptual value Contrast leaves where it was.
    ///
    /// ::arraw::greyPivot for Linear, and the base look's image of it, `L(greyPivot)`, for a look
    /// with a curve (ADR 060, section 2b). Carried so that a pixel under a mask can resolve its
    /// own contrast about the same pivot (::arraw::amountsAt).
    float contrastPivot = greyPivot;

    /// @brief What the raised value is multiplied by to bring grey back.
    ///
    /// `contrastPivot^(1 - contrastSlope)`, worked out once: a power law through
    /// the pivot written as a multiply and a power rather than as a divide, a
    /// power and a multiply. With no contrast asked for it is exactly one, so
    /// the stage returns precisely the value it was given.
    float contrastScale = 1.0F;

    /// @brief How far the dark tones move, at the peak of their region.
    ///
    /// In the perceptual coordinate, where the controls act. The window each
    /// shift is spread over lives in the chain; the plan carries how far.
    float shadowShift = 0.0F;

    /// @copydoc shadowShift
    float highlightShift = 0.0F;

    /// @copydoc shadowShift
    float blackShift = 0.0F;

    /// @copydoc shadowShift
    float whiteShift = 0.0F;

    friend bool operator==(const TonePlan&, const TonePlan&) = default;
};

// The resolution functions below take a finite setting already inside its
// range and never throw: the planner calls them once for the photograph, and a
// pixel may call them for its own setting (ADR 044). Each body is the
// expression the planner has always used, so the results are the same bits.

/// @brief Resolves Exposure into a linear gain.
/// @param exposure Exposure in stops, finite and inside its range.
/// @return The gain.
[[nodiscard]] inline float exposureGainFor(float exposure) noexcept {
    return std::exp2(exposure);
}

/// @brief Resolves Contrast into how steeply the tone scale rises through middle grey.
///
/// The slider is the exponent's scale: a hundred is a perceptual slope of
/// 1.41 at the pivot, minus a hundred its reciprocal, so equal moves in
/// either direction undo one another (ADR 013).
/// @param contrast Contrast setting, finite and inside its range.
/// @return The exponent the tone scale is raised to.
[[nodiscard]] inline float contrastSlopeFor(float contrast) noexcept {
    return std::exp2(contrast / (2.0F * steepestContrast));
}

/// @brief Resolves a contrast slope into what the raised value is multiplied by.
/// @param slope Exponent from ::arraw::contrastSlopeFor.
/// @param pivot The perceptual value Contrast leaves fixed; ::arraw::greyPivot for Linear.
/// @return `pivot^(1 - slope)`.
[[nodiscard]] inline float contrastScaleFor(float slope, float pivot = greyPivot) noexcept {
    return std::pow(pivot, 1.0F - slope);
}

/// @brief Resolves Shadows or Highlights into how far the region moves.
///
/// Shadows and Highlights reach further than Blacks and Whites, because a
/// region has room to move and an end does not; the amounts are chosen so that
/// no two controls together can fold the tone scale back on itself (ADR 013).
/// @param setting Setting, finite and inside its range.
/// @return The shift the chain adds at the peak of the region.
[[nodiscard]] constexpr float regionalShiftFor(float setting) noexcept {
    return regionalReach * setting / strongestToneControl;
}

/// @brief Resolves Blacks or Whites into how far the end moves.
/// @param setting Setting, finite and inside its range.
/// @return The shift the chain adds at the peak of the end.
[[nodiscard]] constexpr float endpointShiftFor(float setting) noexcept {
    return endpointReach * setting / strongestToneControl;
}

/// @brief Resolves Basic Tone into the coefficients of the chain.
/// @param amounts Settings, finite and inside their ranges.
/// @param pivot The perceptual value Contrast leaves fixed; ::arraw::greyPivot for Linear.
/// @return The tone plan.
[[nodiscard]] inline TonePlan resolveTone(const ToneAmounts& amounts,
                                          float pivot = greyPivot) noexcept {
    const float slope = contrastSlopeFor(amounts.contrast);
    return {.exposureGain = exposureGainFor(amounts.exposure),
            .shapesTone = amounts.contrast != 0.0F || amounts.shadows != 0.0F ||
                          amounts.highlights != 0.0F || amounts.blacks != 0.0F ||
                          amounts.whites != 0.0F,
            .contrastSlope = slope,
            .contrastPivot = pivot,
            .contrastScale = contrastScaleFor(slope, pivot),
            .shadowShift = regionalShiftFor(amounts.shadows),
            .highlightShift = regionalShiftFor(amounts.highlights),
            .blackShift = endpointShiftFor(amounts.blacks),
            .whiteShift = endpointShiftFor(amounts.whites)};
}

/// @brief Shapes one luminance through the base look's curve and the tone controls, in their
/// fixed order.
///
/// The base look's curve acts first, on the perceptual coordinate, so every control after it acts
/// on the look's output (ADR 060, section 2b). Contrast is a straight line in log--log through the
/// grey pivot: monotone everywhere, never negative, and continuing smoothly past white rather than
/// flattening into it. The four regional controls are smooth windows added on
/// top, each fading out where the next one's territory begins (ADR 013).
/// @param tone Resolved tone controls.
/// @param baseCurve The base look's curve; skipped when inactive.
/// @param luminance Linear luminance to shape.
/// @return The shaped linear luminance.
///
/// Mirrored by `src/gpu/shaders/develop.frag`, which must change with it.
[[nodiscard]] inline float shapeLuminance(const TonePlan& tone, const CurvePlan& baseCurve,
                                          float luminance) {
    float value = toPerceptual(luminance);
    if (baseCurve.active) {
        value = evaluateCurve(baseCurve, value);
    }
    value = tone.contrastScale * std::pow(value, tone.contrastSlope);

    // The global shape first, then the regions, then the ends -- each reading
    // what the one before it left, and each moving its region by little enough
    // that no combination can fold the tone scale back on itself (ADR 013).
    value += tone.shadowShift * shadowWeight(value);
    value += tone.highlightShift * highlightWeight(value);
    value += tone.blackShift * blackWeight(value);
    value += tone.whiteShift * whiteWeight(value);
    return toLinear(std::max(value, 0.0F));
}

/// @brief Luminance at or below which tone treats a colour as black.
///
/// Below it a luminance cannot be told from black, and the ratio the tone
/// controls scale the colour by could be denormal or overflow, which GPUs flush
/// where CPUs do not. Both backends therefore take the lifted branch on the same
/// side of this value, a normal float far under anything a photograph holds.
/// NaN fails the comparison and lifts too. Mirrored by `liftedBlackThreshold` in
/// `src/gpu/shaders/develop.frag`.
inline constexpr float liftedBlackThreshold = 1.0e-20F;

/// @brief Applies the tone controls to a colour, through its luminance.
///
/// Tone shapes brightness and the colour follows by the ratio, so hue and
/// saturation come through untouched and colour work stays in Oklab where
/// ADR 010 puts it. A colour with no brightness has no ratio to scale by, and
/// takes the shaped value neutrally — which is what a lifted black is.
/// @param tone Resolved tone controls.
/// @param baseCurve The base look's curve; skipped when inactive.
/// @param colour Colour in the working encoding.
/// @return The colour with its tone shaped.
///
/// Mirrored by `src/gpu/shaders/develop.frag`, which must change with it.
[[nodiscard]] constexpr Colour shapeTone(const TonePlan& tone, const CurvePlan& baseCurve,
                                         Colour colour) {
    if (!tone.shapesTone) {
        return colour;
    }

    const float luminance = colorspaces::workingLuminance[0] * colour[0] +
                            colorspaces::workingLuminance[1] * colour[1] +
                            colorspaces::workingLuminance[2] * colour[2];
    if (!(luminance > liftedBlackThreshold)) {
        const float lifted = shapeLuminance(tone, baseCurve, 0.0F);
        return {lifted, lifted, lifted};
    }

    const float ratio = shapeLuminance(tone, baseCurve, luminance) / luminance;
    return {colour[0] * ratio, colour[1] * ratio, colour[2] * ratio};
}

/// @brief The source's minimum channel at which a pixel starts to count as blown (ADR 061).
///
/// One stop below LibRaw's clip level of 1; the band that ends at ::arraw::clipBandHigh is one EV
/// wide.
inline constexpr float clipBandLowValue = 0.5F;

/// @brief The source's minimum channel from which a pixel is wholly blown (ADR 061).
///
/// A little below 1, to absorb white levels that land a little short of it.
inline constexpr float clipBandHigh = 0.99F;

/// @brief Rolls a colour's brightest values toward white rather than clipping.
///
/// The shoulder that ends the chain (ADR 010), as a bend in luminance: below
/// the knee nothing moves, above it the excess is compressed ever harder, so
/// the result approaches white without ever reaching it and two values that
/// would both have clipped stay apart. The bend starts at slope one, so a
/// gradient shows no edge where it begins.
///
/// Colour fades with it. Something genuinely overexposed loses colour as it
/// brightens, so as a value is pulled down its chroma is faded toward the
/// neutral of the same luminance — the "path to white". Brightness is the
/// shoulder's, colour is the fade's: the luminance that comes out is the one
/// the bend asked for either way.
/// @param shoulderKnee Luminance at which highlights begin to roll (::arraw::shoulderKneeFor).
/// @param colour Colour in the working encoding, possibly above white.
/// @return The colour with its highlights rolled.
///
/// Mirrored by `src/gpu/shaders/develop.frag`, which must change with it.
[[nodiscard]] constexpr Colour rollHighlights(float shoulderKnee, Colour colour) {
    const float luminance = colorspaces::workingLuminance[0] * colour[0] +
                            colorspaces::workingLuminance[1] * colour[1] +
                            colorspaces::workingLuminance[2] * colour[2];
    if (!(luminance > shoulderKnee)) {
        return colour;
    }

    const float headroom = 1.0F - shoulderKnee;
    const float above = (luminance - shoulderKnee) / headroom;
    const float rolled = shoulderKnee + headroom * (above / (1.0F + above));

    const float ratio = rolled / luminance;
    // Chroma fades as the square of how far the value was pulled down, times
    // its square root: gentle while the roll is gentle, complete by the time
    // the value is being crushed into white.
    const float chroma = ratio * std::sqrt(ratio);
    return {rolled + chroma * (colour[0] * ratio - rolled),
            rolled + chroma * (colour[1] * ratio - rolled),
            rolled + chroma * (colour[2] * ratio - rolled)};
}

/// @brief Where the clip signal moves a blown pixel (ADR 061, ADR 064).
enum class ClipTarget {
    /// Toward neutral white (::arraw::whitenClipped): a developed render, where blown stays white.
    White,
    /// Toward the pixel's largest channel (::arraw::neutralizeClipped): a linear render, where a
    /// blown pixel keeps its level and loses only the white balance's cast.
    LargestChannel,
};

/// @brief Gives the clip signal of a pixel as it entered the chain (ADR 061).
///
/// `s = smoothstep(low, high, min(source))`: 0 at and below @p clipBandLow, 1 from
/// ::arraw::clipBandHigh. The one expression both blends read.
/// @param clipBandLow ::arraw::PointwisePlan::clipBandLow, above 0.
/// @param source The pixel as it entered the chain, in the source's encoding.
/// @return The signal, from 0 to 1.
///
/// Mirrored by `src/gpu/shaders/develop.frag`, which must change with it.
[[nodiscard]] constexpr float clipSignal(float clipBandLow, Colour source) {
    const float least = std::min({source[0], source[1], source[2]});
    const float x =
        std::clamp((least - clipBandLow) * (1.0F / (clipBandHigh - clipBandLow)), 0.0F, 1.0F);
    return x * x * (3.0F - 2.0F * x);
}

/// @brief Blends a pixel the sensor clipped to white, after the shoulder (ADR 061).
///
/// The clip signal is `s = smoothstep(low, high, min(source))`, from the pixel as it entered the
/// pointwise chain, so masks, Presence, curves, Basic Tone and white balance cannot move it. The
/// blend `colour + s * (1 - colour)` moves toward neutral white, so it never adds chroma, and a
/// pixel with `s = 0` is returned untouched: everything more than one EV below saturation keeps
/// ADR 010's bits.
/// @param clipBandLow ::arraw::PointwisePlan::clipBandLow; 0 turns the blend off.
/// @param source The pixel as it entered the chain, in the source's encoding.
/// @param colour The developed colour after the shoulder, in the working encoding.
/// @return The colour blended toward white by the clip signal.
///
/// Mirrored by `src/gpu/shaders/develop.frag`, which must change with it.
[[nodiscard]] constexpr Colour whitenClipped(float clipBandLow, Colour source, Colour colour) {
    if (!(clipBandLow > 0.0F)) {
        return colour;
    }
    const float s = clipSignal(clipBandLow, source);
    if (!(s > 0.0F)) {
        return colour;
    }
    return {colour[0] + s * (1.0F - colour[0]), colour[1] + s * (1.0F - colour[1]),
            colour[2] + s * (1.0F - colour[2])};
}

/// @brief Moves a pixel the sensor clipped toward its largest channel (ADR 064, section 2).
///
/// The linear render's blend in place of ::arraw::whitenClipped: the decode clipped every
/// white-balanced channel at 1, so a blown pixel is neutral under the white balance it was
/// decoded with, and a new white balance would give it a cast. `colour + s * (max(colour) -
/// colour)`, with the same signal `s` from the source, takes the cast away and keeps the pixel's
/// level. It is scale-invariant, so the Exposure gain before it does not change where it acts,
/// and a pixel with `s = 0` is returned untouched. Written `(1 - s) * colour + s * max(colour)`,
/// so that a wholly blown pixel (`s = 1`) is exactly neutral.
/// @param clipBandLow ::arraw::PointwisePlan::clipBandLow; 0 turns the blend off.
/// @param source The pixel as it entered the chain, in the source's encoding.
/// @param colour The colour with the white balance and Exposure gains applied.
/// @return The colour moved toward its largest channel by the clip signal.
///
/// Mirrored by `src/gpu/shaders/develop.frag`, which must change with it.
[[nodiscard]] constexpr Colour neutralizeClipped(float clipBandLow, Colour source, Colour colour) {
    if (!(clipBandLow > 0.0F)) {
        return colour;
    }
    const float s = clipSignal(clipBandLow, source);
    if (!(s > 0.0F)) {
        return colour;
    }
    // std::max(a, b) is `a < b ? b : a`, which the shader spells out alike.
    const float largest = std::max(std::max(colour[0], colour[1]), colour[2]);
    const float keep = 1.0F - s;
    return {keep * colour[0] + s * largest, keep * colour[1] + s * largest,
            keep * colour[2] + s * largest};
}

/// @brief Applies the clip blend a plan names, after the shoulder.
/// @param target Where the blend moves a blown pixel.
/// @param clipBandLow ::arraw::PointwisePlan::clipBandLow; 0 turns the blend off.
/// @param source The pixel as it entered the chain, in the source's encoding.
/// @param colour The colour after the shoulder.
/// @return ::arraw::whitenClipped or ::arraw::neutralizeClipped of @p colour.
[[nodiscard]] constexpr Colour blendClipped(ClipTarget target, float clipBandLow, Colour source,
                                            Colour colour) {
    return target == ClipTarget::LargestChannel ? neutralizeClipped(clipBandLow, source, colour)
                                                : whitenClipped(clipBandLow, source, colour);
}

/// @brief Checks the tone settings are finite and clamps them into their ranges.
/// @param settings Tone adjustments to read.
/// @return The exposure and Basic Tone controls, ready for ::arraw::resolveTone.
/// @throws std::invalid_argument if one is not finite; the first in the order
/// exposure, contrast, shadows, highlights, blacks, whites is the one named.
[[nodiscard]] ToneAmounts toneAmountsOf(const ToneSettings& settings);

/// @brief Resolves tone settings into the coefficients of the chain.
/// @param settings Tone adjustments to resolve.
/// @return Exposure gain and tone coefficients for the pointwise chain.
/// @throws std::invalid_argument if a tone setting is not finite.
[[nodiscard]] TonePlan tonePlanFor(const ToneSettings& settings);

/// @brief Works out where the highlight roll-off bends.
///
/// The amount is where the knee sits: none leaves it out of reach, full brings
/// it down to half of white. The plan carries the knee rather than the amount
/// so that the chain has a comparison to make rather than a setting to
/// interpret (ADR 011).
/// @param settings Settings to resolve.
/// @return The knee, in linear luminance; infinity for no roll-off.
/// @throws std::invalid_argument if the setting is not finite.
[[nodiscard]] float shoulderKneeFor(const ToneSettings& settings);

} // namespace arraw
