#pragma once

#include <Diagnostics.h>
#include <ExportPresets.h>
#include <ExternalTools.h>

#include <QJsonObject>
#include <QJsonValue>

#include <cstddef>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace arraw {

/// Version of the external tools file this arraw writes.
inline constexpr int externalToolsVersion = 1;

/// Name of the external tools file inside the configuration directory.
inline constexpr const char* externalToolsFileName = "external-tools.json";

/// Largest external tools file that is read, in bytes.
inline constexpr std::size_t maxToolsFileSize = 1024 * 1024;

/// @brief One entry of the tools file: what it said, and what arraw made of it.
struct ToolEntry {
    QJsonValue raw;                   ///< The entry as read, so that unknown keys survive.
    std::optional<ExternalTool> tool; ///< The decoded tool; absent when unusable.
    std::string name;                 ///< Its name as written (or as normalised, if usable).
    std::string reason;               ///< Why it is unusable; empty when usable.
};

/// @brief The tools file, decoded but still holding everything it said.
struct ParsedTools {
    std::vector<ToolEntry> entries; ///< Every entry, in file order.

    /// @brief Folders to look for programs in, by platform ("linux", "windows", "macos").
    std::map<std::string, std::vector<std::string>> searchPaths;

    /// Keys of `searchPaths` as read that arraw does not use: other platforms, and known ones
    /// whose list is malformed.
    QJsonObject otherSearchPaths;
    std::optional<std::string> workRoot; ///< Folder for working folders, when the file sets one.
    /// Top-level keys as read that arraw does not use: unknown ones, and known ones whose value
    /// is malformed (`workRoot`, `searchPaths`).
    QJsonObject others;
    ExportPresetFileState state = ExportPresetFileState::Read; ///< What the file is.
    int version = externalToolsVersion;                        ///< Version the file declares.
    std::string problem;                                       ///< Why it is unreadable.
};

/// @brief Reads the text of a tools file.
///
/// Never throws for the content: a file that cannot be read is reported with the state
/// Unreadable. Reports unknown keys, unusable entries and a newer version to the log. A tool
/// is usable when its name is valid and unique (folded) and ::arraw::validateTool finds nothing.
/// A malformed `workRoot` or `searchPaths` is reported and not used, but kept as read.
/// @param text File contents.
/// @param log Where to report.
/// @param subject The file, for the log.
[[nodiscard]] ParsedTools readExternalTools(std::string_view text, DiagnosticLog& log,
                                            const std::optional<std::filesystem::path>& subject);

/// @brief Writes the tools as the current version of the file.
///
/// Entries in name order (unusable ones by their name, nameless ones last); usable entries keep
/// the unknown keys they were read with; entries whose names fold alike, and nameless ones, keep
/// their order, so the same one is used when the file is read again; unusable ones are written as
/// they were read. Values that were malformed as read are written back unchanged unless the
/// matching decoded value is set, which replaces them.
/// @param parsed What to write; its state is ignored, the store decides whether to write.
[[nodiscard]] std::string writeExternalTools(const ParsedTools& parsed);

/// @brief Orders entries by folded name; nameless ones last.
///
/// Meant for a stable sort: names that fold alike compare equal, so the first in file order stays
/// the one that is used.
[[nodiscard]] bool entryBefore(const ToolEntry& a, const ToolEntry& b);

/// @brief Gives the entry of a tool, keeping the unknown keys of the entry it replaces.
/// @param tool The tool to encode.
/// @param previous Entry it replaces; null for none.
/// @throws std::invalid_argument when the name or the tool is not valid.
[[nodiscard]] ToolEntry toolEntry(const ExternalTool& tool, const ToolEntry* previous);

/// @brief Writes a tool as an entry of the tools file, indented.
/// @param tool The tool to encode.
/// @return The entry's JSON text; pasted between the brackets of `tools`, it reads back.
/// @throws std::invalid_argument when the name or the tool is not valid.
[[nodiscard]] std::string externalToolToJson(const ExternalTool& tool);

} // namespace arraw
