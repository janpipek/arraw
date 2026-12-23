#pragma once

#include <filesystem>
#include <map>
#include <optional>

namespace arraw {

/// @brief Files by the key their path is compared by (see ::arraw::pathKey), each with the path
///        to report.
using FilesByKey = std::map<std::filesystem::path, std::filesystem::path>;

/// @brief Gives the key a path is compared by: canonical where it can be, else lexically normal.
/// @param path Path to key.
/// @return The key; links are resolved as far as they exist, and letter case is kept.
[[nodiscard]] std::filesystem::path pathKey(const std::filesystem::path& path);

/// @brief Finds the file among some that a path names.
///
/// By key first; then, when the path exists, by asking the file system, which also sees a name
/// that differs only in case on a case-insensitive one, or a hard link. A batch is small, so the
/// second pass's cost does not matter.
/// @param path Path to look for.
/// @param files The files by ::arraw::pathKey, each with the path to report.
/// @return The reported path of the file @p path names, or nothing.
[[nodiscard]] std::optional<std::filesystem::path> sameFileIn(const std::filesystem::path& path,
                                                              const FilesByKey& files);

} // namespace arraw
