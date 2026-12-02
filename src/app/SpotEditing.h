#pragma once

#include "MaskEditing.h"

#include <DevelopState.h>
#include <Spots.h>

#include <QPointF>
#include <QSettings>

#include <optional>

/// @file
/// The geometry of editing spots (ADR 058, section 7): hit tests, placement, drags and resizes.
///
/// Spots are stored in the sensor frame, drawn in the corrected frame through the lens's forward
/// map (as the render does), and edited in the corrected frame's long-edge metric, where circles
/// are circles. A source disc is kept inside the **corrected frame** (all of what the Spots stage
/// reads), not the crop. The automatic source prefers a place inside the crop, so its handle is
/// visible.
///
/// Each edit is a develop state a front end emits through the edit protocol: the state at the
/// press is the baseline, and every intermediate state is built from it, never from the previous
/// move (::arraw::withSpotReplaced with the result of ::arraw::app::draggedSpot).

namespace arraw::app {

/// @brief Distance from a placed spot's destination to its automatic source, in long-edge units.
inline constexpr double spotSourceDistance = 0.10;

/// @brief Least distance from destination to automatic source, in radii, so the two discs never
/// meet.
inline constexpr double spotSourceSeparation = 2.5;

/// @brief Factor a spot's radius grows by for one step of ::arraw::app::steppedSpotRadius.
inline constexpr float spotResizeFactor = 1.25F;

/// @brief Smallest reach of a spot's handle dots, in logical pixels.
inline constexpr double spotHandleFloor = 4.0;

/// @brief A grabbable part of a spot.
enum class SpotHandle {
    None,        ///< Nothing.
    Destination, ///< The dot at the destination's centre: moves the destination alone.
    Source,      ///< The dot at the source's centre, or the source disc: moves the source alone.
    Body,        ///< The destination disc away from its dot: moves both ends together.
};

/// @brief A spot and the part of it under the pointer.
struct SpotHit {
    SpotId spot{};                        ///< The spot.
    SpotHandle handle = SpotHandle::None; ///< The part grabbed.

    friend bool operator==(const SpotHit&, const SpotHit&) = default;
};

/// @brief Radius, feather and mode a new spot is placed with.
struct SpotStyle {
    float radius = defaultSpotRadius;   ///< Radius, in long-edge units.
    float feather = defaultSpotFeather; ///< Feather, 0 to 1.
    SpotMode mode = SpotMode::Heal;     ///< Mode.

    friend bool operator==(const SpotStyle&, const SpotStyle&) = default;
};

/// @brief Reads the style of new spots, using the defaults for missing or invalid values.
///
/// Radius and feather are kept under `spots/`, clamped to their ranges; the mode as "clone" or
/// "heal".
/// @param store Settings to read.
[[nodiscard]] SpotStyle restoreSpotStyle(QSettings& store);

/// @brief Stores the style of new spots.
/// @param style Style to keep.
/// @param store Settings to write.
void saveSpotStyle(const SpotStyle& style, QSettings& store);

/// @brief What a spot draws, in widget logical pixels.
struct SpotMarks {
    QPointF destination; ///< Centre of the destination disc.
    QPointF source;      ///< Centre of the source disc.
    double radius = 0.0; ///< Radius of both discs on screen.
    double inner = 0.0;  ///< Radius of the feather ring: `radius * (1 - feather)`.
};

/// @brief Gives where a spot is drawn.
/// @param spot Spot to draw.
/// @param mapping Where the corrected frame lies in the widget, and the lens shown.
[[nodiscard]] SpotMarks spotMarks(const Spot& spot, const MaskViewMapping& mapping);

/// @brief Finds the spot part under a position.
///
/// The selected spot is looked at first, then the others from the last in the list to the first (a
/// later spot is drawn on top). Dots win over discs: the nearest dot within the reach (see
/// ::arraw::app::spotHandleFloor), ties to the earlier candidate. Then, in the same order, a
/// destination disc gives Body and a source disc Source.
/// @param state State holding the spots.
/// @param mapping Where they are drawn.
/// @param position Pointer position in widget logical pixels.
/// @param selected Selected spot, if any.
/// @param reach Largest reach of a dot, in logical pixels.
/// @return The hit, or nothing.
[[nodiscard]] std::optional<SpotHit> spotAt(const DevelopState& state,
                                            const MaskViewMapping& mapping, QPointF position,
                                            std::optional<SpotId> selected,
                                            double reach = maskHandleReach);

/// @brief Makes a new spot where the pointer pressed, with its source chosen automatically.
///
/// The source is 0.10 long-edge units (at least 2.5 radii) to the right of the destination on
/// screen: the first of right, left, below and above whose disc fits inside the crop, else inside
/// the corrected frame, else the right one; then clamped into the corrected frame.
/// @param press Pointer position in widget logical pixels.
/// @param mapping Where the corrected frame lies in the widget.
/// @param style Radius, feather and mode of the new spot.
/// @return The spot, its id unset (::arraw::withSpotAdded gives it), or nothing when the press is
/// beside the picture.
[[nodiscard]] std::optional<Spot> placedSpot(QPointF press, const MaskViewMapping& mapping,
                                             const SpotStyle& style);

/// @brief Moves a spot part by a pointer drag, from the spot as it was at the press.
///
/// The destination centre stays inside the corrected frame; the source disc stays inside it. An
/// end already outside its range never jumps and only moves inward. An end that does not move is
/// copied bit for bit.
/// @param atPress Spot at the press.
/// @param handle Part grabbed.
/// @param press Pointer position at the press.
/// @param pointer Pointer position now.
/// @param mapping Where the spot is drawn.
/// @return The spot as dragged; @p atPress for no handle or no movement.
[[nodiscard]] Spot draggedSpot(const Spot& atPress, SpotHandle handle, QPointF press,
                               QPointF pointer, const MaskViewMapping& mapping);

/// @brief Gives a spot another radius, pulling the source disc back inside the frame if needed.
/// @param spot Spot as it was at the start of the gesture.
/// @param radius New radius, clamped to the limits; a non-finite one changes nothing.
/// @param mapping Where the spot is drawn.
/// @return The spot with the radius; the destination is never touched.
[[nodiscard]] Spot resizedSpot(const Spot& spot, float radius, const MaskViewMapping& mapping);

/// @brief Gives the radius a number of steps from another.
/// @param radius Radius to start from.
/// @param steps Steps, negative to shrink.
/// @return The radius times ::arraw::app::spotResizeFactor per step, clamped to the limits; the
/// default for a non-finite @p radius.
[[nodiscard]] float steppedSpotRadius(float radius, int steps) noexcept;

/// @brief Keeps a selection only while its spot exists.
/// @param state State to look in.
/// @param selected Selected spot, if any.
/// @return @p selected if @p state holds it, else nothing.
[[nodiscard]] std::optional<SpotId> reconciledSpotSelection(const DevelopState& state,
                                                            std::optional<SpotId> selected);

} // namespace arraw::app
