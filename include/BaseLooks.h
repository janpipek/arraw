#pragma once

#include <ToneCurveSettings.h>

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace arraw {

/// @brief Id of the Linear base look: no baseline exposure and no base curve, the rendering every
/// photograph had before base looks existed (ADR 060).
inline constexpr std::string_view linearBaseLook = "linear";

/// @brief Longest id of a base look, in characters.
inline constexpr std::size_t maximumBaseLookIdLength = 32;

/// @brief Id of the base look a photograph is developed under.
///
/// A token of `[a-z0-9-]`, at most ::arraw::maximumBaseLookIdLength characters. It is kept as it
/// was read even when this build does not know it (it comes from a newer build), and written back
/// unchanged until a photographer picks a look (ADR 060, section 5). The default is Linear, the
/// neutral every document assumes.
struct BaseLookId {
    /// @brief The token, such as `standard`.
    std::string token{linearBaseLook};

    friend bool operator==(const BaseLookId&, const BaseLookId&) = default;
};

/// @brief Description of one base look, for panels, the command line and scripts.
///
/// The definition (baseline exposure and curve) stays private (ADR 060, section 7): ids and names
/// are all a front end binds to.
struct BaseLookInfo {
    /// @brief Stable id, a token of `[a-z0-9-]`.
    std::string_view id;

    /// @brief Name a front end shows; separate from the id, and free to change.
    std::string_view name;

    /// @brief Whether the look is offered for choosing; false once a newer look supersedes it. A
    /// superseded look stays resolvable and is shown only on photographs that use it.
    bool offered;
};

/// @brief Lists the base looks this build knows, oldest first.
/// @return Every look, superseded ones included; valid for the life of the program.
[[nodiscard]] std::span<const BaseLookInfo> baseLooks();

/// @brief Gives the id of the base look a new RAW photograph starts with.
/// @return The newest look that is a default for new photographs, for instance `standard`.
[[nodiscard]] std::string_view defaultBaseLook();

/// @brief Gives the base curve a look applies, for a curve editor to draw.
///
/// For display only: a front end may not build a render from it. The baseline exposure and the
/// rest of the definition stay private (ADR 060, section 7). Resolved as a render resolves the id:
/// an id this build does not know gives the curve of the look a render would use instead.
/// @param id Id of the look, such as `standard`.
/// @return The curve on the perceptual coordinate; the identity for Linear.
[[nodiscard]] ToneCurve baseLookCurve(std::string_view id);

/// @brief Tells whether a text is an id of the form a base look has.
/// @param id Text to check.
/// @return `true` for a non-empty token of `[a-z0-9-]` of at most ::arraw::maximumBaseLookIdLength
/// characters, whether or not this build knows such a look.
[[nodiscard]] bool isWellFormedBaseLookId(std::string_view id) noexcept;

} // namespace arraw
