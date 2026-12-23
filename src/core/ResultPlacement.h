#pragma once

#include <filesystem>
#include <functional>
#include <string>

namespace arraw {

/// @brief Switches that steer ::arraw::placeResult, for tests.
struct ResultPlacementSeams {
    /// @brief Whether to take the copy path as if the folder were on another file system.
    bool forceCopy = false;

    /// @brief Whether to behave as if the file system had no hard links.
    bool noLinks = false;

    /// @brief Function called with each chosen path just before the move is tried.
    std::function<void(const std::filesystem::path&)> beforeMove;
};

/// @brief Moves a tool's result to a free name in a folder, never replacing anything.
///
/// A name is free when the folder holds no entry whose stem equals it, compared without regard to
/// letter case, with any extension, a sidecar included. The first free of `<stem><suffix>`,
/// `<stem><suffix>_2`, `<stem><suffix>_3`, ... is taken. The move does not replace: on POSIX it
/// links and unlinks, with an exclusively created placeholder where links are unsupported; on
/// Windows it moves without replacement. Across file systems the file is first copied to a hidden
/// `.arraw-result-<random>` in the folder, then renamed the same way. A name taken meanwhile gives
/// the next free number.
///
/// Stem, suffix and extension are UTF-8. A failure to remove the source after a copy is ignored:
/// the result is placed and the source is left behind.
/// @param file Result to move; it is gone afterwards.
/// @param folder Folder to place it in; it must exist.
/// @param stem Stem of the new name.
/// @param suffix Text appended to the stem, such as `-pano`; may be empty.
/// @param extension Extension, with or without the dot; may be empty.
/// @param seams Test switches.
/// @return Path of the placed file.
/// @throws std::runtime_error if the file cannot be placed; no hidden file is left behind.
[[nodiscard]] std::filesystem::path placeResult(const std::filesystem::path& file,
                                                const std::filesystem::path& folder,
                                                const std::string& stem, const std::string& suffix,
                                                const std::string& extension,
                                                const ResultPlacementSeams& seams = {});

} // namespace arraw
