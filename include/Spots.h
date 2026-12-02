#pragma once

#include <BrushStrokes.h>

#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

/// @file
/// Spots: round patches of a photograph replaced by a copy of another place of it, to remove dust
/// and blemishes (ADR 058). A spot lives in the sensor frame, so it follows the photograph through
/// crop, rotation and lens corrections.

namespace arraw {

/// @brief Largest number of spots one photograph holds (ADR 058, section 1).
inline constexpr std::size_t maximumSpots = 64;

/// @brief Smallest radius of a spot, in long-edge units of the sensor frame (ADR 058, amendment).
inline constexpr float minimumSpotRadius = 0.001F;

/// @brief Largest radius of a spot, in long-edge units of the sensor frame.
inline constexpr float maximumSpotRadius = 0.10F;

/// @brief Radius a new spot starts with, in long-edge units of the sensor frame.
inline constexpr float defaultSpotRadius = 0.02F;

/// @brief Feather a new spot starts with.
inline constexpr float defaultSpotFeather = 0.5F;

/// @brief Identity of one spot, unique within a photograph's state.
///
/// Never zero for a spot in a state; the counter ::arraw::DevelopState::nextSpotId starts at 1.
struct SpotId {
    /// @brief The number.
    std::uint32_t value = 0;

    friend bool operator==(const SpotId&, const SpotId&) = default;
    friend auto operator<=>(const SpotId&, const SpotId&) = default;
};

/// @brief How a spot fills its disc.
enum class SpotMode {
    Clone, ///< Copies the source as it is.
    Heal,  ///< Copies the source's texture, matched to the tone around the destination.
};

/// @brief One spot: a disc at the destination filled from the disc at the source.
struct Spot {
    /// @brief Identity within the photograph.
    SpotId id{};

    /// @brief Centre of the disc to repair, in the normalised sensor frame (ADR 009).
    SensorPoint destination{0.5F, 0.5F};

    /// @brief Centre of the disc to copy, in the normalised sensor frame.
    SensorPoint source{0.5F, 0.5F};

    /// @brief Radius of both discs, in long-edge units of the sensor frame.
    float radius = defaultSpotRadius;

    /// @brief Softness of the edge, 0 to 1; the inner radius is `radius * (1 - feather)`.
    float feather = defaultSpotFeather;

    /// @brief Way of filling the disc.
    SpotMode mode = SpotMode::Heal;

    friend bool operator==(const Spot&, const Spot&) = default;
};

/// @brief Spells a mode as the text documents hold.
/// @param mode Mode to spell.
/// @return `"clone"` or `"heal"`; empty for a value that is neither.
[[nodiscard]] std::string_view spotModeName(SpotMode mode) noexcept;

/// @brief Reads a mode from its text.
/// @param name Text, matched exactly and case-sensitively.
/// @return The mode, or nothing when @p name is not `"clone"` or `"heal"`.
[[nodiscard]] std::optional<SpotMode> spotModeNamed(std::string_view name) noexcept;

/// @brief Checks a spot on its own.
///
/// Every number finite; both centres within 0 to 1 on each axis (the bounds are allowed); the
/// radius within ::arraw::minimumSpotRadius to ::arraw::maximumSpotRadius; the feather within 0 to
/// 1; the mode one of the two. The id is not checked: ::arraw::validate(const DevelopState&)
/// does, against the counter. That the source disc stays inside the frame is the front end's job
/// (`app::SpotEditing`, ADR 058, section 7), not this function's, because a state knows no aspect
/// ratio.
/// @param spot Spot to check.
/// @throws std::invalid_argument naming the field that is wrong.
void validate(const Spot& spot);

/// @brief Brings a spot into range.
///
/// Positions are clamped to 0 to 1, the radius to ::arraw::minimumSpotRadius to
/// ::arraw::maximumSpotRadius and the feather to 0 to 1. The id and the mode are kept. The
/// result passes ::arraw::validate(const Spot&).
/// @param spot Spot to bring into range.
/// @return The spot in range.
/// @throws std::invalid_argument if a number is not finite or the mode is unknown, as clamping
/// cannot repair either.
[[nodiscard]] Spot normalised(Spot spot);

} // namespace arraw
