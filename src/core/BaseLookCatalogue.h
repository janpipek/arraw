#pragma once

#include <BaseLooks.h>
#include <ToneCurveSettings.h>

#include <string_view>

namespace arraw {

/// @brief What a base look is: a baseline exposure and a base tone curve (ADR 060, section 4).
///
/// A value type apart from the catalogue, so that a look obtained another way (fitted to a
/// photograph, say) can be resolved the same way.
struct BaseLookDefinition {
    /// @brief Gain applied before everything else, in EV.
    float baselineEv = 0.0F;

    /// @brief Curve on the perceptual coordinate, at most ::arraw::maximumCurvePoints points,
    /// resolved by ::arraw::curvePlanFor; the identity for none.
    ToneCurve curve{};

    friend bool operator==(const BaseLookDefinition&, const BaseLookDefinition&) = default;
};

/// @brief A base look as a render reads it: the definition an id stands for.
struct ResolvedBaseLook {
    /// @brief Id of the catalogue entry the definition is from; may differ from the id asked for.
    std::string_view id;

    /// @brief The definition; lives as long as the program.
    const BaseLookDefinition* definition = nullptr;

    /// @brief Whether the id asked for is one this build knows; false when @p id is a fallback.
    bool known = true;
};

/// @brief Finds a look of the catalogue by its exact id.
/// @param id Id to look for.
/// @return The definition, or null for an id the catalogue does not hold.
[[nodiscard]] const BaseLookDefinition* findBaseLook(std::string_view id) noexcept;

/// @brief Resolves an id to the look a render uses.
///
/// A known id gives its own look. An unknown one comes from a newer build and is not an error: it
/// gives the newest known look of the same family (the id before a trailing `-N`), else the newest
/// default (::arraw::defaultBaseLook) (ADR 060, section 5).
/// @param id Id as read from a document.
/// @return The look to use, never null.
[[nodiscard]] ResolvedBaseLook resolveBaseLook(std::string_view id) noexcept;

} // namespace arraw
