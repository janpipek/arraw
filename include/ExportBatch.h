#pragma once

#include <DecodeOptions.h>
#include <ExportNaming.h>
#include <ImageBuffer.h>
#include <Snapshots.h>

#include <cstddef>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace arraw {

/// @brief Decoded pixels that several exports share, with how they were decoded.
struct SharedPixels {
    /// @brief The decoded image.
    std::shared_ptr<const ImageBuffer> image;

    /// @brief Options the image was decoded with.
    DecodeOptions options;
};

/// @brief A photograph to export.
struct ExportItem {
    /// @brief File the photograph is read from.
    std::filesystem::path input;

    /// @brief The photograph opened already, when the caller has it.
    std::optional<OpenDocument> document;

    /// @brief The decoded pixels, when the caller has them.
    std::optional<SharedPixels> pixels;

    /// @brief File to write, or nothing to name it by the batch's ::arraw::ExportNaming.
    std::optional<std::filesystem::path> destination;

    /// @brief Other files of the same shot (a camera JPEG beside a RAW) that no export replaces.
    std::vector<std::filesystem::path> companions;
};

/// @brief What stands in the way of writing a destination.
enum class PreflightState {
    Ready,     ///< Nothing; the file can be written.
    Exists,    ///< A file is there already; a dangling link, or a path that cannot be
               ///< checked, counts as existing.
    IsInput,   ///< The destination is an input or a companion of the batch.
    Duplicate, ///< An earlier item of the batch has the same destination.
};

/// @brief What preflight found for one item.
struct PreflightEntry {
    /// @brief Position of the item in the batch.
    std::size_t index = 0;

    /// @brief File the item would be written to.
    std::filesystem::path destination;

    /// @brief What stands in the way, which of the states first applies in the order
    ///        IsInput, Duplicate, Exists.
    PreflightState state = PreflightState::Ready;

    /// @brief The file in the way: the input or companion for IsInput, the earlier item's input
    ///        for Duplicate; empty otherwise.
    std::filesystem::path conflict;
};

/// @brief Names the files of a batch and checks each against everything it could damage.
///
/// A destination is the item's own, or `<folder>/<stem>.<suffix>` by @p naming (numbered under
/// DuplicateNames::Number, which also keeps clear of every input and every item's own
/// destination, but not of companions). Each is then checked against every input and companion
/// of the batch, by ASCII letter case on a case-insensitive file system, against the earlier
/// destinations, and against the file system. Earlier destinations are compared normalised and
/// by ASCII letter case, on every OS, as numbering does: preflight cannot ask the file system
/// about a file that has not been written yet. Writes nothing.
/// @param items Photographs to export.
/// @param naming How to name the items that have no destination.
/// @return One entry per item, in order.
[[nodiscard]] std::vector<PreflightEntry> preflightExports(std::span<const ExportItem> items,
                                                           const ExportNaming& naming);

} // namespace arraw
