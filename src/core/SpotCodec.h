#pragma once

#include "LocalAdjustmentCodec.h"

#include <DevelopState.h>
#include <Diagnostics.h>
#include <Spots.h>

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

/// @file
/// The format-neutral half of reading and writing spots (ADR 058, section 8).
///
/// As ::arraw::readLocalAdjustments does for masks: a document format turns each spot it finds
/// into ::arraw::SpotFields, and ::arraw::readSpots applies every rule of reading to the lot.
/// Writing goes the other way through ::arraw::writtenFields. The formats keep only their syntax.

namespace arraw {

/// @brief One spot as a document holds it: flat fields `id`, `mode`, `destinationX`,
/// `destinationY`, `sourceX`, `sourceY`, `radius`, `feather`, and whatever else the document had.
struct SpotFields {
    /// @brief The fields, in the order the document gave them.
    FieldList fields;

    /// @brief What is wrong with the entry as a whole, such as "it is not an object"; empty if
    /// nothing.
    std::string problem;
};

/// @brief What reading a list of spots gave.
struct ReadSpots {
    /// @brief The spots kept, in the order of the document.
    std::vector<Spot> spots;

    /// @brief The counter: the stored one, repaired to be above every id kept; at least 1.
    SpotId next{1};
};

/// @brief Applies the rules of reading to the spots a document holds.
///
/// Dropped with a ::arraw::Notice::SpotDropped warning, naming position, id and reason: an entry
/// that is not a structure, a missing or malformed id, a missing, non-text or unknown mode, a
/// number that is missing, not a number or not finite, a duplicate id (the later one) and every
/// entry from the sixty-fifth on. Ignored with ::arraw::Notice::SpotFieldIgnored: an unknown
/// field. Clamped with ::arraw::Notice::SettingClamped, under the key `spots[position].field`: the
/// positions, the radius and the feather, each compared as the float the spot holds. The counter
/// is the stored one raised above every id kept; a stored one that is not a whole number of at
/// least 1 is reported with ::arraw::Notice::SettingMalformed.
/// @param entries Spots as the document gave them, in order.
/// @param storedNext The counter the document gave, when it gave one.
/// @param log Where the warnings go.
/// @param subject Photograph the document belongs to, when known.
/// @return The spots kept and the repaired counter.
[[nodiscard]] ReadSpots readSpots(std::span<const SpotFields> entries,
                                  std::optional<double> storedNext, DiagnosticLog& log,
                                  const std::optional<std::filesystem::path>& subject);

/// @brief Turns a spot into the fields a document writes.
///
/// In the order `id`, `mode`, `destinationX`, `destinationY`, `sourceX`, `sourceY`, `radius`,
/// `feather`. Numbers are the doubles whose shortest text reads back as the float, the mode is
/// its ::arraw::spotModeName, and the id is a double.
/// @param spot Spot to write.
/// @return The fields.
[[nodiscard]] WrittenFields writtenFields(const Spot& spot);

} // namespace arraw
