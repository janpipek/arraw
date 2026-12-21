#include "ExportNaming.h"

#include "PathKeys.h"
#include "RawImport.h"

#include <ExportBatch.h>

#include <algorithm>
#include <array>
#include <functional>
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

} // namespace

std::string_view suffixOf(ImageFileFormat format) {
    switch (format) {
    case ImageFileFormat::Jpeg:
        return "jpg";
    case ImageFileFormat::Png:
        return "png";
    case ImageFileFormat::Tiff:
        return "tif";
    case ImageFileFormat::Dng:
        return "dng";
    }
    return "jpg";
}

std::filesystem::path withSuffix(const std::filesystem::path& path, ImageFileFormat format) {
    constexpr std::array<std::u8string_view, 6> known{u8".jpg", u8".jpeg", u8".png",
                                                      u8".tif", u8".tiff", u8".dng"};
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
        (format == ImageFileFormat::Tiff && (current == u8".tif" || current == u8".tiff")) ||
        (format == ImageFileFormat::Dng && current == u8".dng");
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
/// @param avoid Tells a name that may not be given out; empty for none.
std::vector<std::filesystem::path>
numberedTargets(std::span<const std::filesystem::path> sources, const std::filesystem::path& folder,
                ImageFileFormat format, std::set<std::u8string>& taken,
                std::u8string (*key)(const std::filesystem::path&),
                const std::function<bool(const std::filesystem::path&)>& avoid = {}) {
    std::vector<std::filesystem::path> targets;
    targets.reserve(sources.size());
    for (const auto& source : sources) {
        const std::filesystem::path wanted = plainTarget(source, folder, format);
        std::filesystem::path candidate;
        for (int n = 1;; ++n) {
            candidate = numberedPath(wanted, n);
            if (!(avoid && avoid(candidate)) && taken.insert(key(candidate)).second) {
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

/// @brief Finder of the images a new file would change the sidecar name of.
///
/// By `sidecarPath` an image shares `<stem>.xmp` with no other image of its stem, except that a
/// RAW only gives way to another RAW. A new file of the same stem therefore moves the sidecar of
/// an image that is not a RAW, or of a RAW when the new file is one too. Each folder is listed
/// once.
class SidecarMoves {
public:
    /// @brief Finds an image whose sidecar name a file at a path would change.
    /// @param destination Path the file would be written to.
    /// @return The image, or nothing (also when the destination exists: it is replaced and moves
    ///         no sidecar name).
    std::optional<std::filesystem::path> find(const std::filesystem::path& destination) {
        std::error_code error;
        if (std::filesystem::symlink_status(destination, error).type() !=
            std::filesystem::file_type::not_found) {
            return std::nullopt;
        }
        const std::u8string stem = nameKey(destination.stem());
        const std::u8string name = destination.filename().u8string();
        const bool newRaw = rawimport::hasRawExtension(destination);
        for (const Image& image : imagesIn(destination.parent_path())) {
            if (image.stem == stem && image.name != name && (!image.raw || newRaw)) {
                return image.path;
            }
        }
        return std::nullopt;
    }

private:
    /// @brief An image of a folder.
    struct Image {
        std::filesystem::path path; ///< Its path.
        std::u8string stem;         ///< Its stem, in lower case.
        std::u8string name;         ///< Its file name, case kept (another case is another file).
        bool raw = false;           ///< Whether it is a RAW.
    };

    /// @brief Lists the images of a folder, once per folder.
    /// @param folder Folder to list; empty is the current one.
    /// @return The images, none when the folder cannot be read.
    const std::vector<Image>& imagesIn(const std::filesystem::path& folder) {
        // Keyed as the file system sees the folder, letter case kept: /out/A and /out/a are
        // two folders on Linux.
        const auto [at, fresh] = folders_.try_emplace(pathKey(folder));
        if (fresh) {
            std::error_code error;
            std::filesystem::directory_iterator it(folder.empty() ? "." : folder, error);
            for (; !error && it != std::filesystem::directory_iterator{}; it.increment(error)) {
                const std::filesystem::path& path = it->path();
                const bool raw = rawimport::hasRawExtension(path);
                if (raw || isOtherImage(path)) {
                    at->second.push_back(
                        {path, nameKey(path.stem()), path.filename().u8string(), raw});
                }
            }
        }
        return at->second;
    }

    /// @brief Checks whether a path has the extension of a non-RAW image.
    static bool isOtherImage(const std::filesystem::path& path) {
        std::u8string extension = lowered(path.extension().u8string());
        if (!extension.empty()) {
            extension.erase(0, 1); // The dot.
        }
        return std::ranges::any_of(rawimport::otherImageExtensions, [&](std::string_view known) {
            return std::ranges::equal(
                extension, known, [](char8_t a, char b) { return a == static_cast<char8_t>(b); });
        });
    }

    std::map<std::filesystem::path, std::vector<Image>> folders_; ///< Images by folder key.
};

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

std::optional<std::filesystem::path> sidecarMovedBy(const std::filesystem::path& destination) {
    return SidecarMoves{}.find(destination);
}

std::filesystem::path suggestedExportPath(const std::filesystem::path& source,
                                          ImageFileFormat format) {
    SidecarMoves moves;
    const std::filesystem::path wanted = suggestedPath(source, format);
    const std::u8string own = pathNameKey(source);
    for (int n = 1;; ++n) {
        std::filesystem::path candidate = numberedPath(wanted, n);
        if (pathNameKey(candidate) != own && !moves.find(candidate)) {
            return candidate;
        }
    }
}

std::filesystem::path suggestedPath(const std::filesystem::path& source, ImageFileFormat format) {
    std::filesystem::path name = source.stem();
    name += "." + std::string(suffixOf(format));
    return source.parent_path() / name;
}

std::vector<PreflightEntry> preflightExports(std::span<const ExportItem> items,
                                             const ExportNaming& naming) {
    SidecarMoves moves;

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
            const auto numbered = numberedTargets(
                inputs, naming.folder, naming.format, taken, &pathNameKey,
                [&](const std::filesystem::path& name) { return moves.find(name).has_value(); });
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
            } else if (const auto image = moves.find(entry.destination)) {
                entry.state = PreflightState::MovesSidecar;
                entry.conflict = *image;
            }
        }
        entries.push_back(std::move(entry));
    }
    return entries;
}

} // namespace arraw
