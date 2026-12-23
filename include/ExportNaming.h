#pragma once

#include <ImageExport.h>

#include <filesystem>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace arraw {

/// @brief What an export of several photographs does when two would take one file name.
enum class DuplicateNames {
    Refuse, ///< Keep the plain name for each; a repeat is reported as a duplicate.
    Number, ///< Number a repeat: `_2`, `_3`, … (see ::arraw::preflightExports).
};

/// @brief Where and under which names an export of several photographs writes.
struct ExportNaming {
    /// @brief Folder the files go to; empty puts each file beside its photograph.
    std::filesystem::path folder;

    /// @brief Format being written, which gives the suffix.
    ImageFileFormat format = ImageFileFormat::Jpeg;

    /// @brief What to do with photographs of one stem.
    DuplicateNames duplicates = DuplicateNames::Number;
};

/// @brief What an export does with a destination that already holds a file.
enum class CollisionPolicy {
    Refuse,    ///< Fail the file.
    Overwrite, ///< Replace the file.
    Skip,      ///< Leave the file and go on.
};

/// @brief Gives the extension a format is written with, without the dot.
/// @param format File format.
/// @return "jpg", "png", "tif" or "dng".
[[nodiscard]] std::string_view suffixOf(ImageFileFormat format);

/// @brief Gives a path the extension of a format.
///
/// Replaces a known image extension (jpg, jpeg, png, tif, tiff, dng, in any case)
/// that is not the format's own; keeps one that is; appends otherwise, so
/// "shot.v2" becomes "shot.v2.jpg".
/// @param path Path the user chose.
/// @param format Format being written.
[[nodiscard]] std::filesystem::path withSuffix(const std::filesystem::path& path,
                                               ImageFileFormat format);

/// @brief Suggests where to export a photograph: beside it, under its own name.
/// @param source File the photograph was read from.
/// @param format Format being written.
/// @return `<folder of source>/<stem of source>.<suffix>`.
[[nodiscard]] std::filesystem::path suggestedPath(const std::filesystem::path& source,
                                                  ImageFileFormat format);

/// @brief Finds an image whose sidecar name a new file at a path would change.
///
/// The rule ::arraw::preflightExports applies (state MovesSidecar), for a caller that has one
/// explicit destination, such as a save dialog. Looks at the folder; writes nothing. A destination
/// that already exists (or cannot be checked) gives nothing, as in preflight, because replacing it
/// moves no sidecar name.
/// @param destination Path the file would be written to.
/// @return The image whose settings the file would detach, or nothing.
[[nodiscard]] std::optional<std::filesystem::path>
sidecarMovedBy(const std::filesystem::path& destination);

/// @brief Suggests where to export a photograph so that no other image loses its sidecar.
///
/// As ::arraw::suggestedPath, but numbered (`_2`, `_3`, …) past a name that
/// ::arraw::sidecarMovedBy answers for, and past the photograph itself.
/// @param source File the photograph was read from.
/// @param format Format being written.
/// @return The first of the names that is neither of those.
[[nodiscard]] std::filesystem::path suggestedExportPath(const std::filesystem::path& source,
                                                        ImageFileFormat format);

/// @brief Names the files of an export of several photographs into one folder.
///
/// Each file is `<stem of its source>.<suffix>`; a stem met again, in ASCII letter case, gets `_2`,
/// `_3`, … so that two photographs from different folders never write the same file, and no name
/// is a path in sources (the export never replaces a photograph). Deterministic: the first
/// photograph of a stem keeps the plain name.
///
/// Limits: letter case is folded for ASCII only, Unicode normalisation is not applied, and paths
/// are compared as text, so `/out/./x` and relative sources are not matched to the folder.
/// @param sources Files the photographs were read from, in the order to name them.
/// @param folder Folder to write to.
/// @param format Format being written.
/// @return One path per source, in the same order; empty for no sources.
[[nodiscard]] std::vector<std::filesystem::path>
targetPaths(std::span<const std::filesystem::path> sources, const std::filesystem::path& folder,
            ImageFileFormat format);

/// @brief Gives a path its n-th numbered name: `<stem>_<n>.<ext>` beside it.
///
/// A path with no extension gives `<stem>_<n>`.
/// @param path Path to number.
/// @param n Number; 1 or less gives @p path itself.
/// @return The numbered path, built from path parts so a non-ASCII name stays intact.
[[nodiscard]] std::filesystem::path numberedPath(const std::filesystem::path& path, int n);

/// @brief Gives a path no file occupies, numbering it when needed.
/// @param path Path wanted.
/// @return @p path if nothing exists there, else the first of `_2`, `_3`, … that is free. A
///         dangling symlink counts as existing.
/// @throws std::filesystem::filesystem_error if a path cannot be checked.
///
/// The answer holds only at the moment of the call: another writer may take the path afterwards.
[[nodiscard]] std::filesystem::path uniquePath(const std::filesystem::path& path);

} // namespace arraw
