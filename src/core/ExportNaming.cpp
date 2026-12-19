#include "ExportNaming.h"

#include <ExportBatch.h>

#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <system_error>

namespace arraw {

namespace {

/// @brief Lower-cases ASCII, which is all an extension or a name comparison needs.
std::u8string lowered(std::u8string text) {
    std::ranges::transform(text, text.begin(), [](char8_t c) {
        return (c >= u8'A' && c <= u8'Z') ? static_cast<char8_t>(c - u8'A' + u8'a') : c;
    });
    return text;
}

/// @brief Gives the key a path is compared by: its generic UTF-8 form in lower case.
///
/// Names compare in lower case on every platform: a folder may be case-insensitive.
std::u8string nameKey(const std::filesystem::path& path) {
    return lowered(path.generic_u8string());
}

/// @brief Gives the key a path is looked up by among files: normalised, links resolved as far as
///        they exist.
std::filesystem::path pathKey(const std::filesystem::path& path) {
    std::error_code error;
    std::filesystem::path key = std::filesystem::weakly_canonical(path, error);
    return error ? path.lexically_normal() : key;
}

using FilesByKey = std::map<std::filesystem::path, std::filesystem::path>;

/// @brief Finds the file among some that a path names.
///
/// By key first; then, when the path exists, by asking the file system, which also sees a name
/// that differs only in case on a case-insensitive one, or a hard link. A batch is small.
/// @param path Path to look for.
/// @param files The files by pathKey, each with the path to report.
/// @return The reported path of the file @p path names, or nothing.
std::optional<std::filesystem::path> sameFileIn(const std::filesystem::path& path,
                                                const FilesByKey& files) {
    if (const auto found = files.find(pathKey(path)); found != files.end()) {
        return found->second;
    }
    std::error_code error;
    if (!std::filesystem::exists(path, error)) {
        return std::nullopt;
    }
    for (const auto& [key, reported] : files) {
        if (isSameFile(path, key)) {
            return reported;
        }
    }
    return std::nullopt;
}

} // namespace

std::string_view suffixOf(ImageFileFormat format) {
    switch (format) {
    case ImageFileFormat::Jpeg:
        return "jpg";
    case ImageFileFormat::Png:
        return "png";
    case ImageFileFormat::Tiff:
        return "tif";
    }
    return "jpg";
}

std::filesystem::path withSuffix(const std::filesystem::path& path, ImageFileFormat format) {
    constexpr std::array<std::u8string_view, 5> known{u8".jpg", u8".jpeg", u8".png", u8".tif",
                                                      u8".tiff"};
    const std::u8string current = lowered(path.extension().u8string());
    const std::filesystem::path dotted = "." + std::string(suffixOf(format));
    if (std::ranges::find(known, current) == known.end()) {
        std::filesystem::path result = path;
        result += dotted;
        return result;
    }
    const bool own =
        (format == ImageFileFormat::Jpeg && (current == u8".jpg" || current == u8".jpeg")) ||
        (format == ImageFileFormat::Png && current == u8".png") ||
        (format == ImageFileFormat::Tiff && (current == u8".tif" || current == u8".tiff"));
    if (own) {
        return path;
    }
    std::filesystem::path result = path;
    return result.replace_extension(dotted);
}

std::filesystem::path numberedPath(const std::filesystem::path& path, int n) {
    if (n <= 1) {
        return path;
    }
    std::filesystem::path name = path.stem();
    name += "_" + std::to_string(n);
    name += path.extension();
    return path.parent_path() / name;
}

std::filesystem::path uniquePath(const std::filesystem::path& path) {
    for (int n = 1;; ++n) {
        std::filesystem::path candidate = numberedPath(path, n);
        std::error_code error;
        const auto status = std::filesystem::symlink_status(candidate, error);
        if (status.type() == std::filesystem::file_type::not_found) {
            return candidate;
        }
        if (error) {
            throw std::filesystem::filesystem_error("cannot check export path", candidate, error);
        }
    }
}

namespace {

/// @brief Gives the plain destination of a source: `<folder>/<stem>.<suffix>`.
///
/// An empty folder means the source's own folder.
std::filesystem::path plainTarget(const std::filesystem::path& source,
                                  const std::filesystem::path& folder, ImageFileFormat format) {
    std::filesystem::path plain = source.stem();
    plain += "." + std::string(suffixOf(format));
    return (folder.empty() ? source.parent_path() : folder) / plain;
}

/// @brief Names each source in a folder, numbering a name that is taken.
/// @param sources Files to name; each gives a stem.
/// @param folder Folder of the names.
/// @param format Format whose suffix the names have.
/// @param taken Keys of the names to avoid; the names given out are added.
/// @param key Gives the key of a path in @p taken.
std::vector<std::filesystem::path>
numberedTargets(std::span<const std::filesystem::path> sources, const std::filesystem::path& folder,
                ImageFileFormat format, std::set<std::u8string>& taken,
                std::u8string (*key)(const std::filesystem::path&)) {
    std::vector<std::filesystem::path> targets;
    targets.reserve(sources.size());
    for (const auto& source : sources) {
        const std::filesystem::path wanted = plainTarget(source, folder, format);
        std::filesystem::path candidate;
        for (int n = 1;; ++n) {
            candidate = numberedPath(wanted, n);
            if (taken.insert(key(candidate)).second) {
                break;
            }
        }
        targets.push_back(std::move(candidate));
    }
    return targets;
}

/// @brief Gives the key of a path for comparing names: normalised, ASCII letter case folded.
std::u8string pathNameKey(const std::filesystem::path& path) {
    return nameKey(pathKey(path));
}

} // namespace

std::vector<std::filesystem::path> targetPaths(std::span<const std::filesystem::path> sources,
                                               const std::filesystem::path& folder,
                                               ImageFileFormat format) {
    std::set<std::u8string> taken;
    for (const auto& source : sources) {
        taken.insert(nameKey(source));
    }
    return numberedTargets(sources, folder, format, taken, &nameKey);
}

std::filesystem::path suggestedPath(const std::filesystem::path& source, ImageFileFormat format) {
    std::filesystem::path name = source.stem();
    name += "." + std::string(suffixOf(format));
    return source.parent_path() / name;
}

std::vector<PreflightEntry> preflightExports(std::span<const ExportItem> items,
                                             const ExportNaming& naming) {
    // The names of the items that have none of their own.
    std::vector<std::filesystem::path> named(items.size());
    {
        std::vector<std::size_t> unnamed;
        std::vector<std::filesystem::path> inputs;
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (items[i].destination) {
                named[i] = *items[i].destination;
            } else {
                unnamed.push_back(i);
                inputs.push_back(items[i].input);
            }
        }
        if (naming.duplicates == DuplicateNames::Number) {
            // Avoid every input and every explicit destination; companions are left to the
            // check below.
            std::set<std::u8string> taken;
            for (std::size_t i = 0; i < items.size(); ++i) {
                taken.insert(pathNameKey(items[i].input));
                if (items[i].destination) {
                    taken.insert(pathNameKey(*items[i].destination));
                }
            }
            const auto numbered =
                numberedTargets(inputs, naming.folder, naming.format, taken, &pathNameKey);
            for (std::size_t k = 0; k < unnamed.size(); ++k) {
                named[unnamed[k]] = numbered[k];
            }
        } else {
            for (std::size_t k = 0; k < unnamed.size(); ++k) {
                named[unnamed[k]] = plainTarget(inputs[k], naming.folder, naming.format);
            }
        }
    }

    // Every file the batch reads: none may become a destination.
    FilesByKey reads;
    for (const auto& item : items) {
        reads.emplace(pathKey(item.input), item.input);
        for (const auto& companion : item.companions) {
            reads.emplace(pathKey(companion), companion);
        }
    }

    std::vector<PreflightEntry> entries;
    entries.reserve(items.size());
    std::map<std::u8string, std::size_t> written;
    for (std::size_t i = 0; i < items.size(); ++i) {
        PreflightEntry entry{.index = i, .destination = named[i]};
        const auto earlier = written.emplace(pathNameKey(entry.destination), i);
        if (const auto file = sameFileIn(entry.destination, reads)) {
            entry.state = PreflightState::IsInput;
            entry.conflict = *file;
        } else if (!earlier.second) {
            entry.state = PreflightState::Duplicate;
            entry.conflict = items[earlier.first->second].input;
        } else {
            std::error_code error;
            // A link, dangling or not, and a path that cannot be checked count as existing.
            if (std::filesystem::symlink_status(entry.destination, error).type() !=
                std::filesystem::file_type::not_found) {
                entry.state = PreflightState::Exists;
            }
        }
        entries.push_back(std::move(entry));
    }
    return entries;
}

} // namespace arraw
