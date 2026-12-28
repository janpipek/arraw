#pragma once

#include <CheckpointLadder.h>
#include <DevelopState.h>
#include <ImageBuffer.h>
#include <LensCorrection.h>
#include <Progress.h>
#include <RenderCheckpoint.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <variant>

namespace arraw {

/// @brief Whether a render may enlarge a photograph beyond its own resolution.
enum class Upscale {
    Never,   ///< A request larger than the source is satisfied by the source.
    Allowed, ///< The photograph is interpolated up to the requested size.
};

/// @brief Resampling kernel for a render to a requested size.
enum class ResizeFilter {
    Lanczos3, ///< Windowed sinc of radius 3: sharp, with a little ringing at hard edges.
    Bilinear, ///< Tent kernel: soft, never rings. Widened when shrinking, so it does not alias.
};

/// @brief Level of effort a render spends on being exact.
enum class Quality {
    Export, ///< Full resolution all the way, the result an export would write.
};

/// @brief What a render makes of a photograph.
enum class Rendering {
    /// The whole chain, ending in the working encoding: the photograph as it is developed.
    Developed,
    /// Linear camera values, the contract a decoded RAW has (ADR 064, section 1).
    ///
    /// Noise reduction, the lens corrections, the spots, white balance (as camera-channel gains),
    /// Exposure (as a gain), orientation, rotation and crop, and the requested size apply, and the
    /// clip signal (ADR 061) moves a blown pixel toward its largest channel rather than toward
    /// white. Nothing else of the chain does: no camera matrix, base look, Basic Tone, Presence,
    /// curves, shoulder, colour controls, local adjustments or effects. A RAW only.
    LinearCamera,
};

/// @brief Named position inside the pointwise chain whose values a render can hand back.
///
/// A tap is not a pass boundary: inside the fused pointwise chain a colour is
/// in registers, so there is no buffer to keep (ADR 011). ::arraw::sample asks
/// for one by running the render with the chain stopped there. Each tap names
/// the encoding its samples come back in. The position of each lives in
/// `src/core/ProcessingPlan.h`, beside the chain itself.
enum class Tap {
    /// What the tone curves take in: after white balance, the matrix, exposure
    /// and Basic Tone, before the curves, the shoulder and the colour controls.
    /// Handed back in ::arraw::perceptualEncoding, the coordinate the curves
    /// act in, which is the x-axis of a curve widget (ADR 010, ADR 035).
    CurveInput,
};

/// @brief What a caller wants rendered.
///
/// Defaults to the whole photograph at its own resolution. Both a preview and
/// an export at a chosen size are the same request, which is what keeps them
/// from drifting apart (ADR 007).
struct RenderRequest {
    /// @brief Box to fit the result inside, keeping the aspect ratio.
    ///
    /// A long edge of N is `FitInside{N, N}`.
    struct FitInside {
        std::uint32_t width = 0;  ///< Largest width of the result, in pixels.
        std::uint32_t height = 0; ///< Largest height of the result, in pixels.
    };

    /// @brief Factor to multiply both sides of the cropped photograph by.
    struct Scale {
        double factor = 1.0; ///< Multiplier, finite and positive.
    };

    /// @brief Rectangle of the developed frame to render, in fractions of its sides.
    ///
    /// Measured on the frame after geometry (orientation, rotation and crop),
    /// from its top-left corner: `{0, 0, 1, 1}` is all of it.
    struct Region {
        double left = 0.0;   ///< Left edge, from 0 inclusive.
        double top = 0.0;    ///< Top edge, from 0 inclusive.
        double right = 1.0;  ///< Right edge, above @ref left and at most 1.
        double bottom = 1.0; ///< Bottom edge, above @ref top and at most 1.
    };

    /// @brief Size of the result relative to the cropped photograph, or to the region.
    ///
    /// Empty keeps the photograph's own resolution (the region's, if there is
    /// one). See ::arraw::resolvedSize.
    std::optional<std::variant<FitInside, Scale>> size = std::nullopt;

    /// @brief Part of the developed frame to render, or empty for all of it.
    ///
    /// The region is cut from the frame after geometry, snapped outward to whole
    /// pixels (at least one), and the @ref size then resolves against the
    /// region's pixel size: the result is that part of the frame, at that
    /// scale. A region covering the frame is the same render as none. It is
    /// part of the resize stage (ADR 025), so a checkpoint taken after geometry
    /// serves every region, and moving the region redoes only the last stage.
    /// Each side must be finite, with `0 <= left < right <= 1` and
    /// `0 <= top < bottom <= 1`; anything else is refused with
    /// `std::invalid_argument` when the render is planned.
    std::optional<Region> region = std::nullopt;

    /// @brief Whether a size larger than the photograph enlarges it.
    Upscale upscale = Upscale::Never;

    /// @brief Kernel used when the size changes.
    ResizeFilter filter = ResizeFilter::Lanczos3;

    /// @brief Effort the render spends on exactness.
    Quality quality = Quality::Export;

    /// @brief What the render makes of the photograph; see ::arraw::develop.
    ///
    /// ::arraw::Rendering::LinearCamera is refused with `std::invalid_argument` when the render is
    /// planned for a source that is not in a camera's own encoding, and by ::arraw::developUntil,
    /// ::arraw::resumeFrom and ::arraw::resumeOrDevelop, which no linear render needs yet.
    Rendering rendering = Rendering::Developed;
};

/// @brief Gives the part of a frame a request's region actually renders.
///
/// A region is snapped outward to whole pixels of the frame it is cut from
/// (ADR 025), so what is rendered can be a little larger than what was asked
/// for, and differs between frames of different sizes, such as two pyramid
/// levels. A caller placing the result on screen needs this, not the request.
/// @param request Request whose region is resolved; all of the frame when it has none.
/// @param frame Size of the developed, cropped frame the region is cut from.
/// @return The rendered part, in normalised coordinates of @p frame.
/// @throws std::invalid_argument if the region is invalid or @p frame is empty.
[[nodiscard]] RenderRequest::Region renderedRegion(const RenderRequest& request, ImageSize frame);

/// @brief Resolves a request's size against the size of what is resized.
///
/// That is the photograph's size after its crop, or the size of the request's
/// ::arraw::RenderRequest::region in pixels when it has one; this function does
/// not look at the region, so a caller passes the size it has cut.
///
/// The scale is the factor in a ::arraw::RenderRequest::Scale, or for a
/// ::arraw::RenderRequest::FitInside the
/// smallest that fits both sides in the box. Unless the request allows
/// upscaling the scale is capped at 1. Each side is the cropped side times the
/// scale, rounded, and at least one pixel (and, for a box, at most the box).
/// This is the one place sizes are worked out, so that every backend and
/// caller agrees.
/// @param request What the caller wants rendered.
/// @param cropped Size of the frame (or region) the request is applied to.
/// @return The size of the rendered result; @p cropped if the request has no size.
/// @throws std::invalid_argument if @p cropped is empty, a box has a zero side,
/// a factor is not finite and positive, or the result does not fit a 32-bit side.
[[nodiscard]] ImageSize resolvedSize(const RenderRequest& request, ImageSize cropped);

/// @brief Gives the size of the developed frame at the source's own resolution.
///
/// The size after orientation, rotation and crop: the frame a
/// ::arraw::RenderRequest::region is a fraction of, and the one a size resolves
/// against when the request has no region.
/// @param sourceSize Size of the decoded photograph.
/// @param orientation Camera orientation of the decoded photograph.
/// @param state How the photograph is developed.
/// @return The size of the frame; never empty for a non-empty source.
/// @throws std::invalid_argument as ::arraw::develop does for its geometry.
[[nodiscard]] ImageSize croppedSize(ImageSize sourceSize, ImageOrientation orientation,
                                    const DevelopState& state);

/// @brief Renders a decoded photograph through its develop state.
///
/// The source may be in the working encoding, as anything Qt decoded is, or in
/// a camera's own primaries, as a RAW is. Either way the result is in the
/// working encoding, at ::arraw::workingFormat: the conversion out of camera
/// space is part of developing, not of decoding, because a white balance is
/// only a white balance in the space the sensor recorded (ADR 007).
///
/// With default settings a RAW is converted faithfully and its brightest
/// values are rolled toward white: the shoulder is a stage of the chain rather
/// than an effect a photographer switches on, because a real multiply puts
/// values above white and something has to bring them back (ADR 010). Below
/// its knee nothing else happens. The areas the sensor clipped stay white
/// whatever the exposure, while the shoulder is on (ADR 061).
///
/// Camera orientation and user geometry are applied after colour and tone,
/// with one bilinear resample in linear working colour and premultiplied alpha.
/// Crops are constrained to valid image content. The output has no pending
/// camera orientation. Exact quarter-turns and pixel-aligned crops copy samples.
/// A requested size is then resolved against the cropped size and applied as a
/// separate resize with the request's filter; a size equal to the cropped one
/// leaves the pixels untouched. A request's region is cut from the cropped
/// frame just before that resize, and the size resolves against the cut.
/// The effects (the post-crop vignette) run last, on the resized pixels, at
/// each pixel's place in the crop frame, so a region or a size shows the same
/// falloff as the whole frame (ADR 037); with every effect off they cost nothing.
///
/// Noise reduction runs first and measures its reach in sensor pixels, divided
/// by the source's ::arraw::ImageBuffer::pixelScale, so a reduced copy develops
/// as an approximation of the full photograph (ADR 039). The result carries the
/// source's pixel scale, multiplied by the resize's reduction.
///
/// The lens corrections run after noise reduction and before the chain, in one pass, when the
/// correction has a table; they are given and never looked for, so no caller can skip one it
/// holds a photograph for (ADR 050, section 4). Whoever holds a ::arraw::Photo passes
/// ::arraw::lensCorrectionFor; a caller with pixels alone passes an empty
/// ::arraw::LensCorrection, which costs nothing and changes no bit.
///
/// The state's spots (ADR 058) run after the lens corrections and before the chain, mapped into
/// the corrected frame through the distortion; with none they cost nothing.
///
/// A request for ::arraw::Rendering::LinearCamera keeps noise reduction, the lens corrections,
/// the spots, geometry and the resize, and reduces the chain to the white balance and Exposure
/// gains in camera space, with a blown pixel moved toward its largest channel by the clip signal
/// (ADR 064, section 2); the effects do not run. The result is in the source's camera encoding
/// with the white balance now in the pixels as its applied multipliers: the contract of a decoded
/// RAW, so it can be developed again. Exposure is in the pixels and in no field.
///
/// @param source Decoded photograph, in the working or a camera encoding.
/// @param state How the photograph is developed.
/// @param lens Lens corrections to apply; empty for none.
/// @param request What to render; the default is the whole photograph at its
/// own resolution.
/// @param progress Channel for progress and cancellation (ADR 042), or null
/// for none, which costs nothing and changes no bit of the result.
/// @return A new buffer in the working encoding, or for a linear render in the source's camera
/// encoding with the white balance of @p state applied.
/// @throws std::invalid_argument if @p source is in an encoding development
/// cannot start from, if geometry is invalid, or if @p request is invalid, or asks for a linear
/// render of a source that is not a RAW.
/// @throws ::arraw::Cancelled if @p progress was cancelled before the render finished.
[[nodiscard]] ImageBuffer develop(const ImageBuffer& source, const DevelopState& state,
                                  const LensCorrection& lens, const RenderRequest& request = {},
                                  ProgressChannel* progress = nullptr);

/// @brief Develops a decoded photograph as far as a pass boundary and keeps what is there.
///
/// The CPU's `stopAfter` (ADR 011): the same stages as ::arraw::develop, in the
/// same order and from the same plan, stopped after one. The result is a host
/// checkpoint a later ::arraw::resumeFrom can carry on from, so that an edit
/// that only touches later stages does not pay for the earlier ones.
///
/// The request is read only when @p stopAfter is ::arraw::Stage::Resize or
/// later; earlier stops ignore it, whatever it says, as the GPU does.
/// @param source Decoded photograph, in the working or a camera encoding.
/// @param state How the photograph is developed.
/// @param lens Lens corrections to apply; empty for none.
/// @param stopAfter Last boundary to run. ::arraw::Stage::Denoise leaves the
/// source after noise reduction, as RGBA float in the source's own encoding and
/// pending orientation (the source as it stands when noise reduction is off);
/// ::arraw::Stage::Lens the same after the lens corrections (equal to Denoise's when none is
/// on, and in the corrected frame, ADR 009, when one is);
/// ::arraw::Stage::Spots the same with the spots removed (equal to Lens's when there are none);
/// ::arraw::Stage::Pointwise a result of the source's size with no geometry
/// applied, ::arraw::Stage::Geometry one with no resize, ::arraw::Stage::Resize
/// one with no effects, and ::arraw::Stage::Effects what ::arraw::develop gives.
/// @param request What to render; see ::arraw::develop.
/// @param progress Channel for progress and cancellation, or null; progress is
/// measured against the whole render, so it ends at @p stopAfter's share.
/// @return A host checkpoint; in the working encoding, with no pending
/// orientation, at every boundary after ::arraw::Stage::Spots.
/// @throws std::invalid_argument as ::arraw::develop, if @p stopAfter is not
/// a boundary, and if @p request asks for a linear render.
/// @throws ::arraw::Cancelled if @p progress was cancelled before the render finished.
[[nodiscard]] RenderCheckpoint developUntil(const ImageBuffer& source, const DevelopState& state,
                                            const LensCorrection& lens, Stage stopAfter,
                                            const RenderRequest& request = {},
                                            ProgressChannel* progress = nullptr);

/// @brief Carries a render on from a checkpoint, stopping after a boundary.
///
/// Valid only if the plan this render resolves equals the checkpoint's up to the
/// checkpoint's own boundary (ADR 011), so a tone edit refuses a pointwise
/// checkpoint, a viewport change reuses a geometry one, and a checkpoint of
/// another size, such as one from another pyramid level, is refused. Nothing
/// about the plan is exposed: the engine compares, the caller holds. What it
/// cannot tell apart is two sources of one size and encoding, since the plan has
/// no decode block yet (ADR 012); a caller that changes the pixels under it
/// must drop its checkpoints.
///
/// Resuming costs a copy of the checkpoint's pixels, because the payload is
/// shared and immutable and the stages take their input by value. It is a
/// fraction of the passes it skips; ::arraw::develop itself pays none. From
/// ::arraw::Stage::Denoise there is no copy: the pointwise chain only reads.
///
/// Resuming at the checkpoint's own boundary returns @p from itself, which is
/// equivalent and shares its pixels.
/// @param from Checkpoint to resume from; a host one.
/// @param source Decoded photograph the checkpoint was made from. Still read,
/// for what planning needs.
/// @param state How the photograph is developed now.
/// @param lens Lens corrections now; empty for none.
/// @param stopAfter Last boundary to run; not before the checkpoint's.
/// @param request What to render; read only when @p stopAfter is ::arraw::Stage::Resize or later.
/// @param progress Channel for progress and cancellation, or null; progress
/// starts at the checkpoint's share of the whole render.
/// @return A host checkpoint at @p stopAfter, equal to what ::arraw::developUntil
/// of the same arguments gives, bit for bit.
/// @throws std::invalid_argument if @p from is resident on a device, its plan
/// prefix or pixels do not match this render, @p stopAfter is not a boundary or
/// is before the checkpoint's, @p request asks for a linear render, or as ::arraw::develop.
/// @throws ::arraw::Cancelled if @p progress was cancelled before the render finished.
[[nodiscard]] RenderCheckpoint resumeFrom(const RenderCheckpoint& from, const ImageBuffer& source,
                                          const DevelopState& state, const LensCorrection& lens,
                                          Stage stopAfter, const RenderRequest& request = {},
                                          ProgressChannel* progress = nullptr);

/// @brief Says whether a checkpoint can still serve a render, without rendering.
///
/// The question ::arraw::resumeFrom answers by refusing, asked without the
/// exception: true exactly when the plan this render resolves equals the
/// checkpoint's up to its boundary and the pixels are of the size it would
/// have made (ADR 011), by the same code that rule is applied by. A caller
/// keeping checkpoints asks this to choose which one to resume from, and so
/// tells a stale checkpoint, which is expected, from a bad request, which is
/// not and still throws.
///
/// Where the pixels live is not part of the answer: a resume on the other
/// backend's kind of checkpoint, or on another device's, is refused by the
/// resume itself. The plan is resolved here as the resume would resolve it,
/// so asking first costs one more planning of the render (and, for a resize
/// with alpha, one more opacity scan; see ::arraw::develop).
/// @param from Checkpoint to resume from, on the host or on a device.
/// @param source Decoded photograph the checkpoint was made from.
/// @param state How the photograph is developed now.
/// @param lens Lens corrections now; empty for none.
/// @param stopAfter Last boundary the render would run; not before the checkpoint's.
/// @param request What to render; read only when @p stopAfter is ::arraw::Stage::Resize or later.
/// @return Whether resuming from @p from would be valid.
/// @throws std::invalid_argument if @p stopAfter is not a boundary or is before
/// the checkpoint's, or as ::arraw::develop for @p state and @p request.
[[nodiscard]] bool canResumeFrom(const RenderCheckpoint& from, const ImageBuffer& source,
                                 const DevelopState& state, const LensCorrection& lens,
                                 Stage stopAfter, const RenderRequest& request = {});

/// @brief Renders a photograph through a ladder of checkpoints, resuming from the best one.
///
/// ::arraw::develop to the effects, as ::arraw::developUntil and
/// ::arraw::resumeFrom would chain it, planned and observed as one render: the
/// ladder's deepest rung that the new plan still matches is resumed from, the
/// rungs that no longer match are dropped, and each boundary the render passes
/// before the effects is stored as a rung for the next one (ADR 045). A ladder
/// bound to another source is cleared first, and a rung that is not on the
/// host is dropped. The request is planned before the ladder is touched, so
/// one that cannot be rendered throws and leaves the ladder as it was. A render
/// cancelled part-way keeps the rungs it finished.
/// @param ladder Rungs kept of the source; updated.
/// @param source Decoded photograph, kept alive by the ladder.
/// @param state How the photograph is developed.
/// @param lens Lens corrections to apply; empty for none. A change of them leaves the rungs
/// before the Lens boundary valid, so a toggle decodes and denoises nothing again.
/// @param request What to render; see ::arraw::develop.
/// @param progress Channel for progress and cancellation, or null. The render
/// is measured from the share of the rung it resumes from.
/// @return The checkpoint at the effects, equal to what ::arraw::develop
/// renders, and the boundary resumed from.
/// @throws std::invalid_argument as ::arraw::develop, if @p source is null, and if @p request
/// asks for a linear render.
/// @throws ::arraw::Cancelled if @p progress was cancelled before the render finished.
[[nodiscard]] LadderRender resumeOrDevelop(CheckpointLadder& ladder,
                                           std::shared_ptr<const ImageBuffer> source,
                                           const DevelopState& state, const LensCorrection& lens,
                                           const RenderRequest& request = {},
                                           ProgressChannel* progress = nullptr);

/// @brief Tells whether a render through a ladder would rasterise a brush mask's coverage from
/// nothing, taking at least some modelled time.
///
/// True when some brush of the plan is neither held by the ladder's packed coverage nor in the
/// shared cache, whole or as a list it extends (an appended stroke, or the same strokes behind
/// other pointers, is not "from nothing"), and the modelled time to draw all such brushes (report
/// B7) reaches @p minimumSeconds. False when the ladder holds a host rung at the pointwise pass or
/// beyond that the render would resume from, which draws nothing. A rung on a device does not count
/// (see drawsBrushCoverageOnGpu). Draws,
/// inserts and packs nothing. The window asks it before a render at full size, to show a coarser
/// level first (ADR 044, section 8).
/// @param ladder Ladder the render would go through.
/// @param source Buffer the render would develop.
/// @param state Settings of the render.
/// @param lens Lens corrections of the render.
/// @param request What to render.
/// @param minimumSeconds Least modelled drawing time that counts; 0 for any brush drawn from
/// nothing.
/// @return False for a state without brush masks.
/// @throws std::invalid_argument as ::arraw::develop for @p state and @p request.
[[nodiscard]] bool drawsBrushCoverage(const CheckpointLadder& ladder, const ImageBuffer& source,
                                      const DevelopState& state, const LensCorrection& lens,
                                      const RenderRequest& request = {},
                                      double minimumSeconds = 0.0);

/// @brief Renders a photograph with the pointwise chain stopped at a tap, to measure it.
///
/// ADR 011's `sample(tap)`, the looking verb beside ::arraw::developUntil's
/// continuing one: it hands back pixels and no checkpoint, because a tap is
/// inside a pass. The chain writes the colour at @p tap instead of the
/// developed one; geometry, the region and the resize then run as for
/// ::arraw::develop, in linear light, so the result covers the same frame at the
/// same size as a render of the same request would. Last, the colour is
/// encoded into the tap's encoding. A preview's reduced source therefore gives
/// preview-resolution samples, and the crop decides which pixels are measured.
///
/// Alpha passes through as it does in a render. Nothing earlier can be reused:
/// the only boundary before a tap is the source itself (ADR 035).
/// @param source Decoded photograph, in the working or a camera encoding.
/// @param state How the photograph is developed.
/// @param lens Lens corrections to apply, as a render of the same photograph does; empty for none.
/// @param tap Where in the chain to stop.
/// @param request What to render; see ::arraw::develop.
/// @param progress Channel for progress and cancellation, or null.
/// @return A new ::arraw::workingFormat buffer in the encoding @p tap names
/// (::arraw::perceptualEncoding for ::arraw::Tap::CurveInput), with no pending
/// orientation.
/// @throws std::invalid_argument as ::arraw::develop, and if @p tap is not a tap.
/// @throws ::arraw::Cancelled if @p progress was cancelled before the render finished.
[[nodiscard]] ImageBuffer sample(const ImageBuffer& source, const DevelopState& state,
                                 const LensCorrection& lens, Tap tap,
                                 const RenderRequest& request = {},
                                 ProgressChannel* progress = nullptr);

} // namespace arraw
