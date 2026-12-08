#pragma once

#include <DevelopState.h>
#include <Spots.h>

namespace arraw::test {

/// @brief A state with two spots, one healed and one cloned, and a counter above their ids.
///
/// The same spots as the active ones of `tests/fixtures/sidecars/v3/complete.xmp`.
inline DevelopState stateWithSpots() {
    DevelopState state;
    state.spots = {Spot{.id = SpotId{1},
                        .destination = {0.25F, 0.5F},
                        .source = {0.375F, 0.5F},
                        .radius = 0.02F,
                        .feather = 0.5F,
                        .mode = SpotMode::Heal},
                   Spot{.id = SpotId{3},
                        .destination = {0.75F, 0.25F},
                        .source = {0.625F, 0.25F},
                        .radius = 0.0625F,
                        .feather = 0.0F,
                        .mode = SpotMode::Clone}};
    state.nextSpotId = SpotId{4};
    return state;
}

} // namespace arraw::test
