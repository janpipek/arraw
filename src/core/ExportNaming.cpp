#include "ExportNaming.h"

#include <algorithm>
#include <array>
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

std::vector<std::filesystem::path> targetPaths(std::span<const std::filesystem::path> sources,
                                               const std::filesystem::path& folder,
                                               ImageFileFormat format) {
    std::set<std::u8string> taken;
    for (const auto& source : sources) {
        taken.insert(nameKey(source));
    }
    std::vector<std::filesystem::path> targets;
    targets.reserve(sources.size());
    for (const auto& source : sources) {
        std::filesystem::path plain = source.stem();
        plain += "." + std::string(suffixOf(format));
        const std::filesystem::path wanted = folder / plain;
        std::filesystem::path candidate;
        for (int n = 1;; ++n) {
            candidate = numberedPath(wanted, n);
            if (taken.insert(nameKey(candidate)).second) {
                break;
            }
        }
        targets.push_back(std::move(candidate));
    }
    return targets;
}

std::filesystem::path suggestedPath(const std::filesystem::path& source, ImageFileFormat format) {
    std::filesystem::path name = source.stem();
    name += "." + std::string(suffixOf(format));
    return source.parent_path() / name;
}

} // namespace arraw
