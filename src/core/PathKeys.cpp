#include "PathKeys.h"

#include <ImageExport.h>

#include <system_error>

namespace arraw {

std::filesystem::path pathKey(const std::filesystem::path& path) {
    std::error_code error;
    std::filesystem::path key = std::filesystem::weakly_canonical(path, error);
    return error ? path.lexically_normal() : key;
}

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

} // namespace arraw
