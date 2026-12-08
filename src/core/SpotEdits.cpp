#include "SpotEdits.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <limits>
#include <stdexcept>
#include <utility>

using namespace arraw;

namespace {

/// @brief Finds a spot's place in the list, or refuses an id that is not there.
std::size_t indexOf(const DevelopState& state, SpotId id) {
    const auto found = std::ranges::find(state.spots, id, &Spot::id);
    if (found == state.spots.end()) {
        throw std::invalid_argument(std::format("no spot has the id {}", id.value));
    }
    return static_cast<std::size_t>(found - state.spots.begin());
}

/// @brief Refuses an addition the list cannot take.
void requireRoom(const DevelopState& state) {
    if (state.spots.size() >= maximumSpots) {
        throw std::invalid_argument(
            std::format("a photograph holds at most {} spots", maximumSpots));
    }
    if (!canAddSpot(state)) {
        throw std::invalid_argument("the spot ids have run out");
    }
}

/// @brief Hands out the counter's value and moves the counter on.
SpotId takeId(DevelopState& state) {
    const SpotId id = state.nextSpotId;
    ++state.nextSpotId.value;
    return id;
}

} // namespace

bool arraw::canAddSpot(const DevelopState& state) noexcept {
    return state.spots.size() < maximumSpots && state.nextSpotId.value != 0 &&
           state.nextSpotId.value != std::numeric_limits<std::uint32_t>::max();
}

const Spot* arraw::findSpot(const DevelopState& state, SpotId id) noexcept {
    const auto found = std::ranges::find(state.spots, id, &Spot::id);
    return found == state.spots.end() ? nullptr : &*found;
}

DevelopState arraw::withSpotAdded(DevelopState state, Spot spot) {
    requireRoom(state);
    spot = normalised(spot);
    spot.id = takeId(state);
    state.spots.push_back(spot);
    return state;
}

DevelopState arraw::withSpotRemoved(DevelopState state, SpotId id) {
    const std::size_t index = indexOf(state, id);
    state.spots.erase(state.spots.begin() + static_cast<std::ptrdiff_t>(index));
    return state;
}

DevelopState arraw::withSpotReplaced(DevelopState state, Spot spot) {
    const std::size_t index = indexOf(state, spot.id);
    state.spots[index] = normalised(spot);
    return state;
}
