#pragma once

#include "SettingPresentation.h"

#include <DevelopState.h>
#include <Spots.h>

#include <QString>

namespace arraw::app {

/// @brief Gives the name a spot is shown under: "Spot N", N its 1-based place in the list.
/// @param state State holding the spot.
/// @param id Spot to name.
/// @throws std::invalid_argument if @p id is not in the list.
[[nodiscard]] QString spotDisplayName(const DevelopState& state, SpotId id);

/// @brief Gives the word for a mode: "Clone" or "Heal".
[[nodiscard]] QString spotModeDisplayName(SpotMode mode);

/// @brief Gives the range of the Radius row, in percent of the long edge.
[[nodiscard]] SettingRange spotRadiusRange() noexcept;

/// @brief Gives the range of the Feather row, in percent.
[[nodiscard]] SettingRange spotFeatherRange() noexcept;

/// @brief Gives the presentation of the Radius row.
[[nodiscard]] const SettingPresentation& spotRadiusPresentation();

/// @brief Gives the presentation of the Feather row.
[[nodiscard]] const SettingPresentation& spotFeatherPresentation();

} // namespace arraw::app
