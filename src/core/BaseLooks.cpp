#include "BaseLooks.h"

#include "BaseLookCatalogue.h"

#include <algorithm>
#include <array>
#include <vector>

using namespace arraw;

namespace {

/// @brief One entry of the private catalogue.
struct Entry {
    BaseLookInfo info;
    BaseLookDefinition definition;

    /// @brief Whether new photographs start with the look; the newest such entry is the default.
    bool startsNew;
};

/// @brief The catalogue, oldest first (ADR 060, section 4).
///
/// A shipped look is immutable: a change that alters pixels is a new entry with a new id (such as
/// `standard-2`), never an edit. Entries are never removed. The Standard look is the fit of
/// docs/reviews/claude-opus-5-5_2026-12-10_base-look-fit.md; its last secant is exactly 1, so the
/// curve has no kink where it meets the slope-one continuation above 1.
const std::array<Entry, 2>& catalogue() {
    static const std::array<Entry, 2> entries{{
        {{linearBaseLook, "Linear", true}, {0.0F, ToneCurve{}}, false},
        {{"standard", "Standard", true},
         {1.83F, ToneCurve{std::vector<CurvePoint>{
                     {0.0F, 0.0F}, {0.3F, 0.165F}, {0.6F, 0.512F}, {1.0F, 0.912F}}}},
         true},
    }};
    return entries;
}

/// @brief Cuts a trailing `-N` (digits) off an id, leaving the family.
std::string_view familyOf(std::string_view id) noexcept {
    const std::size_t dash = id.rfind('-');
    if (dash == std::string_view::npos || dash + 1 == id.size() ||
        !std::ranges::all_of(id.substr(dash + 1), [](char c) { return c >= '0' && c <= '9'; })) {
        return id;
    }
    return id.substr(0, dash);
}

} // namespace

std::span<const BaseLookInfo> arraw::baseLooks() {
    static const std::vector<BaseLookInfo> infos = [] {
        std::vector<BaseLookInfo> list;
        for (const Entry& entry : catalogue()) {
            list.push_back(entry.info);
        }
        return list;
    }();
    return infos;
}

std::string_view arraw::defaultBaseLook() {
    const auto& entries = catalogue();
    const auto newest = std::ranges::find_if(entries.rbegin(), entries.rend(),
                                             [](const Entry& entry) { return entry.startsNew; });
    return newest->info.id;
}

bool arraw::isWellFormedBaseLookId(std::string_view id) noexcept {
    return !id.empty() && id.size() <= maximumBaseLookIdLength &&
           std::ranges::all_of(id, [](char c) {
               return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
           });
}

const BaseLookDefinition* arraw::findBaseLook(std::string_view id) noexcept {
    for (const Entry& entry : catalogue()) {
        if (entry.info.id == id) {
            return &entry.definition;
        }
    }
    return nullptr;
}

ResolvedBaseLook arraw::resolveBaseLook(std::string_view id) noexcept {
    const auto& entries = catalogue();
    for (const Entry& entry : entries) {
        if (entry.info.id == id) {
            return {entry.info.id, &entry.definition, true};
        }
    }
    // The family, else the newest look that new photographs start with. That one is always in the
    // catalogue, so the search below always finds something.
    const std::string_view family = familyOf(id);
    const std::string_view fallback = defaultBaseLook();
    for (auto it = entries.rbegin(); it != entries.rend(); ++it) {
        if (familyOf(it->info.id) == family) {
            return {it->info.id, &it->definition, false};
        }
    }
    const auto newest =
        std::ranges::find(entries, fallback, [](const Entry& e) { return e.info.id; });
    return {newest->info.id, &newest->definition, false};
}

ToneCurve arraw::baseLookCurve(std::string_view id) {
    return resolveBaseLook(id).definition->curve;
}
