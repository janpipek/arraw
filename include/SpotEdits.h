#pragma once

#include <DevelopState.h>
#include <Spots.h>

/// @file
/// The edit rules of the spots (ADR 058, section 7), beside those of the local adjustments.

namespace arraw {

/// @name Spot edits
///
/// What the GUI and Python go through to change the list of spots. Each function takes a state by
/// value and returns a new one, so a throw leaves the caller's state as it was. Only the spot
/// edited is normalised (::arraw::normalised): a number out of range is clamped, a non-finite one
/// is refused. The settings, the other spots and the photograph are not looked at.
///
/// Keeping a source disc inside the frame is the front end's job (`app::SpotEditing`), because a
/// state knows no aspect ratio.
///
/// Every function that takes an id throws `std::invalid_argument` for one that is not in the list.
/// @{

/// @brief Tells whether a spot can be added.
/// @param state State to ask about.
/// @return `false` when the list holds ::arraw::maximumSpots, or the counter has run out, so that
/// a front end greys the action out.
[[nodiscard]] bool canAddSpot(const DevelopState& state) noexcept;

/// @brief Finds a spot by its id.
/// @param state State to search.
/// @param id Id to find.
/// @return The spot, or null when the list holds none with that id. Valid until @p state changes.
[[nodiscard]] const Spot* findSpot(const DevelopState& state, SpotId id) noexcept;

/// @brief Appends a spot, giving it the next id.
///
/// The id of @p spot is ignored: the counter's value is taken and the counter incremented, so
/// removing a spot later never frees its id for another.
/// @param state State to add to.
/// @param spot Spot to add, normalised.
/// @return @p state with the spot last in the list, so the new id is `spots.back().id`.
/// @throws std::invalid_argument if the list is full, the counter has run out, or @p spot cannot
/// be normalised.
[[nodiscard]] DevelopState withSpotAdded(DevelopState state, Spot spot);

/// @brief Removes a spot; the counter is left alone.
/// @param state State to remove from.
/// @param id Id of the spot.
/// @return @p state without the spot, the others in their order.
/// @throws std::invalid_argument if no spot has the id.
[[nodiscard]] DevelopState withSpotRemoved(DevelopState state, SpotId id);

/// @brief Replaces a spot in place, by its id.
///
/// What every drag, resize, feather change and mode change calls. The list order is kept.
/// @param state State to edit.
/// @param spot New content of the spot, normalised; its id names the spot replaced.
/// @return @p state with the spot replaced.
/// @throws std::invalid_argument if no spot has the id, or @p spot cannot be normalised.
[[nodiscard]] DevelopState withSpotReplaced(DevelopState state, Spot spot);

/// @}

} // namespace arraw
