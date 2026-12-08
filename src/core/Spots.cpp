#include "Spots.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <stdexcept>
#include <string>

using namespace arraw;

namespace {

/// @brief Throws that a spot's number is not finite.
void requireFinite(float value, const char* name) {
    if (!std::isfinite(value)) {
        throw std::invalid_argument(std::format("the spot's {} is not a finite number", name));
    }
}

/// @brief Throws that a spot's number is outside its range.
void requireWithin(float value, float least, float most, const char* name) {
    if (value < least || value > most) {
        throw std::invalid_argument(
            std::format("the spot's {} {} is outside {} to {}", name, value, least, most));
    }
}

/// @brief Tells whether a mode is one of the two.
bool known(SpotMode mode) {
    return mode == SpotMode::Clone || mode == SpotMode::Heal;
}

} // namespace

std::string_view arraw::spotModeName(SpotMode mode) noexcept {
    switch (mode) {
    case SpotMode::Clone:
        return "clone";
    case SpotMode::Heal:
        return "heal";
    }
    return {};
}

std::optional<SpotMode> arraw::spotModeNamed(std::string_view name) noexcept {
    if (name == "clone") {
        return SpotMode::Clone;
    }
    if (name == "heal") {
        return SpotMode::Heal;
    }
    return std::nullopt;
}

void arraw::validate(const Spot& spot) {
    requireFinite(spot.destination.u, "destination.u");
    requireFinite(spot.destination.v, "destination.v");
    requireFinite(spot.source.u, "source.u");
    requireFinite(spot.source.v, "source.v");
    requireFinite(spot.radius, "radius");
    requireFinite(spot.feather, "feather");
    requireWithin(spot.destination.u, 0.0F, 1.0F, "destination.u");
    requireWithin(spot.destination.v, 0.0F, 1.0F, "destination.v");
    requireWithin(spot.source.u, 0.0F, 1.0F, "source.u");
    requireWithin(spot.source.v, 0.0F, 1.0F, "source.v");
    requireWithin(spot.radius, minimumSpotRadius, maximumSpotRadius, "radius");
    requireWithin(spot.feather, 0.0F, 1.0F, "feather");
    if (!known(spot.mode)) {
        throw std::invalid_argument("the spot's mode is neither clone nor heal");
    }
}

Spot arraw::normalised(Spot spot) {
    requireFinite(spot.destination.u, "destination.u");
    requireFinite(spot.destination.v, "destination.v");
    requireFinite(spot.source.u, "source.u");
    requireFinite(spot.source.v, "source.v");
    requireFinite(spot.radius, "radius");
    requireFinite(spot.feather, "feather");
    if (!known(spot.mode)) {
        throw std::invalid_argument("the spot's mode is neither clone nor heal");
    }
    spot.destination.u = std::clamp(spot.destination.u, 0.0F, 1.0F);
    spot.destination.v = std::clamp(spot.destination.v, 0.0F, 1.0F);
    spot.source.u = std::clamp(spot.source.u, 0.0F, 1.0F);
    spot.source.v = std::clamp(spot.source.v, 0.0F, 1.0F);
    spot.radius = std::clamp(spot.radius, minimumSpotRadius, maximumSpotRadius);
    spot.feather = std::clamp(spot.feather, 0.0F, 1.0F);
    return spot;
}
