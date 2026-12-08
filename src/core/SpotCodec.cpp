#include "SpotCodec.h"

#include <ShortestDecimal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <set>
#include <string_view>

using namespace arraw;

namespace {

/// @brief The largest id a spot may have: the counter above it must still fit.
constexpr double largestId = std::numeric_limits<std::uint32_t>::max() - 1.0;

constexpr std::array<std::string_view, 8> knownKeys{
    "id", "mode", "destinationX", "destinationY", "sourceX", "sourceY", "radius", "feather"};

/// @brief Why an entry is dropped, thrown to the point that reports it.
struct Drop {
    std::string reason;
};

/// @brief Finds the last field of a key, which is the one a document that repeats a key means.
const FieldValue* find(const FieldList& fields, std::string_view key) {
    for (auto it = fields.rbegin(); it != fields.rend(); ++it) {
        if (it->first == key) {
            return &it->second;
        }
    }
    return nullptr;
}

/// @brief Reads an id if the field holds a usable one.
std::optional<std::uint32_t> idOf(const FieldValue* field) {
    if (field == nullptr || !field->number || !std::isfinite(*field->number) ||
        *field->number != std::trunc(*field->number) || *field->number < 1.0 ||
        *field->number > largestId) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(*field->number);
}

/// @brief Spells the id of an entry for a warning; empty when it has none that reads.
std::string idText(const SpotFields& entry) {
    const auto id = idOf(find(entry.fields, "id"));
    return id ? std::to_string(*id) : std::string{};
}

/// @brief Reads one number of a spot, or says why it cannot be read.
double numberOf(const SpotFields& entry, std::string_view key) {
    const FieldValue* field = find(entry.fields, key);
    if (field == nullptr) {
        throw Drop{std::format("'{}' is missing", key)};
    }
    if (field->structured || !field->number) {
        throw Drop{std::format("'{}' is not a number", key)};
    }
    if (!std::isfinite(*field->number)) {
        throw Drop{std::format("'{}' is not a finite number", key)};
    }
    return *field->number;
}

/// @brief Reads one spot, with the warnings that belong to it.
Spot readSpot(std::size_t position, const SpotFields& entry, DiagnosticLog& log,
              const std::optional<std::filesystem::path>& subject) {
    if (!entry.problem.empty()) {
        throw Drop{entry.problem};
    }
    const FieldValue* idField = find(entry.fields, "id");
    if (idField == nullptr) {
        throw Drop{"it has no id"};
    }
    const auto id = idOf(idField);
    if (!id) {
        throw Drop{"its id is not a whole number from 1 to 4294967294"};
    }
    const FieldValue* modeField = find(entry.fields, "mode");
    if (modeField == nullptr) {
        throw Drop{"it has no mode"};
    }
    if (modeField->structured || !modeField->text) {
        throw Drop{"its mode is not text"};
    }
    const auto mode = spotModeNamed(*modeField->text);
    if (!mode) {
        throw Drop{std::format("the mode '{}' is not one this arraw knows", *modeField->text)};
    }
    // Every number is read before any is clamped, so that a drop reports no clamp.
    const double destinationX = numberOf(entry, "destinationX");
    const double destinationY = numberOf(entry, "destinationY");
    const double sourceX = numberOf(entry, "sourceX");
    const double sourceY = numberOf(entry, "sourceY");
    const double radius = numberOf(entry, "radius");
    const double feather = numberOf(entry, "feather");

    for (const auto& [key, value] : entry.fields) {
        if (std::ranges::find(knownKeys, key) == knownKeys.end()) {
            log.record({.notice = Notice::SpotFieldIgnored,
                        .severity = Severity::Warning,
                        .subject = subject,
                        .values = {static_cast<double>(position), std::to_string(*id), key}});
        }
    }
    // Narrow to float first, then compare as the float the spot holds, so that a written boundary
    // value reads back with no notice.
    const auto clamped = [&](double read, std::string_view name, float least, float most) {
        const float narrowed = shortestFloat(std::clamp(read, -1e30, 1e30));
        const float used = std::clamp(narrowed, least, most);
        if (used != narrowed) {
            log.record({.notice = Notice::SettingClamped,
                        .severity = Severity::Warning,
                        .subject = subject,
                        .values = {std::format("spots[{}].{}", position, name), read,
                                   shortestDouble(used)}});
        }
        return used;
    };
    Spot spot;
    spot.id = SpotId{*id};
    spot.mode = *mode;
    spot.destination = {clamped(destinationX, "destinationX", 0.0F, 1.0F),
                        clamped(destinationY, "destinationY", 0.0F, 1.0F)};
    spot.source = {clamped(sourceX, "sourceX", 0.0F, 1.0F),
                   clamped(sourceY, "sourceY", 0.0F, 1.0F)};
    spot.radius = clamped(radius, "radius", minimumSpotRadius, maximumSpotRadius);
    spot.feather = clamped(feather, "feather", 0.0F, 1.0F);
    return spot;
}

} // namespace

ReadSpots arraw::readSpots(std::span<const SpotFields> entries, std::optional<double> storedNext,
                           DiagnosticLog& log,
                           const std::optional<std::filesystem::path>& subject) {
    ReadSpots result;
    std::set<std::uint32_t> seen;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const std::size_t position = i + 1;
        const auto drop = [&](const std::string& reason) {
            log.record({.notice = Notice::SpotDropped,
                        .severity = Severity::Warning,
                        .subject = subject,
                        .values = {static_cast<double>(position), idText(entries[i]), reason}});
        };
        if (i >= maximumSpots) {
            drop(std::format("a photograph holds at most {} spots", maximumSpots));
            continue;
        }
        try {
            Spot spot = readSpot(position, entries[i], log, subject);
            if (!seen.insert(spot.id.value).second) {
                drop(std::format("the id {} is used by an earlier spot", spot.id.value));
                continue;
            }
            result.spots.push_back(spot);
        } catch (const Drop& problem) {
            drop(problem.reason);
        }
    }
    std::uint32_t above = 1;
    for (const Spot& spot : result.spots) {
        above = std::max(above, spot.id.value + 1);
    }
    if (storedNext) {
        if (!std::isfinite(*storedNext) || *storedNext != std::trunc(*storedNext) ||
            *storedNext < 1.0) {
            log.record({.notice = Notice::SettingMalformed,
                        .severity = Severity::Warning,
                        .subject = subject,
                        .values = {std::string("nextSpotId"),
                                   std::string("a whole number of at least 1")}});
        } else {
            above = std::max(
                above,
                static_cast<std::uint32_t>(std::min(
                    *storedNext, static_cast<double>(std::numeric_limits<std::uint32_t>::max()))));
        }
    }
    result.next = SpotId{above};
    return result;
}

WrittenFields arraw::writtenFields(const Spot& spot) {
    const auto num = [](float value) { return WrittenValue{shortestDouble(value)}; };
    return {{"id", WrittenValue{static_cast<double>(spot.id.value)}},
            {"mode", WrittenValue{std::string(spotModeName(spot.mode))}},
            {"destinationX", num(spot.destination.u)},
            {"destinationY", num(spot.destination.v)},
            {"sourceX", num(spot.source.u)},
            {"sourceY", num(spot.source.v)},
            {"radius", num(spot.radius)},
            {"feather", num(spot.feather)}};
}
