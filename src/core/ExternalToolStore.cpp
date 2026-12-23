#include "ConfigFileLock.h"
#include "ExternalToolsJson.h"

#include <ConfigDirectory.h>
#include <ExternalTools.h>

#include <QDateTime>
#include <QString>

#include <algorithm>
#include <fstream>
#include <functional>
#include <system_error>
#include <utility>

namespace arraw {

namespace {

namespace fs = std::filesystem;

/// @brief Gives the key of this platform in the file's `searchPaths`.
constexpr const char* platformKey() {
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#else
    return "linux";
#endif
}

/// @brief Tells whether a name is a built-in's.
bool isBuiltInName(std::string_view name) {
    return std::ranges::any_of(builtInExternalTools(), [&](const ExternalTool& tool) {
        return presetNamesEqual(tool.name, name);
    });
}

/// @brief Finds the first entry whose name folds like name.
ToolEntry* findEntry(ParsedTools& parsed, std::string_view name) {
    const auto it = std::ranges::find_if(
        parsed.entries, [&](const ToolEntry& entry) { return presetNamesEqual(entry.name, name); });
    return it == parsed.entries.end() ? nullptr : &*it;
}

/// @brief Reads the file; Missing when there is none, Unreadable when it cannot be read.
ParsedTools readFile(const fs::path& file, DiagnosticLog& log) {
    std::error_code error;
    if (!fs::exists(file, error)) {
        ParsedTools missing;
        missing.state = ExportPresetFileState::Missing;
        missing.version = 0;
        return missing;
    }
    std::string text;
    std::ifstream in(file, std::ios::binary);
    if (in) {
        text.resize(maxToolsFileSize + 1);
        in.read(text.data(), static_cast<std::streamsize>(text.size()));
        text.resize(static_cast<std::size_t>(in.gcount()));
    }
    if (!in && !in.eof()) {
        ParsedTools unreadable;
        unreadable.state = ExportPresetFileState::Unreadable;
        unreadable.problem = "the file cannot be opened or read";
        log.record({.notice = Notice::ExternalToolsUnreadable,
                    .severity = Severity::Error,
                    .subject = file,
                    .values = {unreadable.problem}});
        return unreadable;
    }
    return readExternalTools(text, log, file);
}

/// @brief Maps a refused change of the file to the store's problem.
ExternalToolProblem problemOf(ConfigFileFailure failure) {
    switch (failure) {
    case ConfigFileFailure::Busy:
        return ExternalToolProblem::Busy;
    case ConfigFileFailure::Newer:
        return ExternalToolProblem::NewerFile;
    case ConfigFileFailure::Unreadable:
        return ExternalToolProblem::UnreadableFile;
    case ConfigFileFailure::Failed:
        break;
    }
    return ExternalToolProblem::WriteFailed;
}

/// @brief Runs one change under the lock: re-read, refuse a file never to be written, apply,
/// replace the file.
void change(const fs::path& directory, const std::function<void(ParsedTools&)>& apply) {
    const fs::path file = directory / externalToolsFileName;
    ParsedTools parsed;
    try {
        changeConfigFile(
            file,
            [&] {
                parsed = readFile(file, discardedDiagnostics());
                ConfigFileCheck check{.version = parsed.version, .problem = parsed.problem};
                if (parsed.state == ExportPresetFileState::Newer) {
                    check.state = ConfigFileCheck::State::Newer;
                } else if (parsed.state == ExportPresetFileState::Unreadable) {
                    check.state = ConfigFileCheck::State::Unreadable;
                }
                return check;
            },
            [&] {
                parsed.state = ExportPresetFileState::Read;
                apply(parsed);
                return writeExternalTools(parsed);
            });
    } catch (const ConfigFileError& error) {
        throw ExternalToolError(problemOf(error.failure()), error.what());
    }
}

/// @brief Throws if name is a built-in's.
void refuseBuiltIn(std::string_view name) {
    if (isBuiltInName(name)) {
        throw ExternalToolError(ExternalToolProblem::BuiltIn,
                                "'" + std::string(name) +
                                    "' is a built-in tool, which is read-only");
    }
}

/// @brief Makes a configured folder absolute, relative ones taken from the directory.
fs::path resolved(const std::string& folder, const fs::path& directory) {
    const fs::path path(std::u8string(folder.begin(), folder.end()));
    return path.is_absolute() ? path : directory / path;
}

} // namespace

ExternalToolStore::ExternalToolStore(std::filesystem::path directory)
    : directory_(std::move(directory)) {}

ExternalToolStore ExternalToolStore::standard() {
    return ExternalToolStore(configDirectory());
}

std::filesystem::path ExternalToolStore::file() const {
    return directory_ / externalToolsFileName;
}

ExternalToolCatalog ExternalToolStore::read(DiagnosticLog& log) const {
    ParsedTools parsed = readFile(file(), log);
    std::ranges::stable_sort(parsed.entries, entryBefore);
    ExternalToolCatalog catalog;
    catalog.state = parsed.state;
    catalog.version = parsed.version;
    catalog.problem = parsed.problem;
    catalog.tools = builtInExternalTools();
    for (const ToolEntry& entry : parsed.entries) {
        if (entry.tool) {
            ExternalTool tool = *entry.tool;
            tool.shadowed = isBuiltInName(tool.name);
            catalog.tools.push_back(std::move(tool));
        } else {
            catalog.unusable.push_back({.name = entry.name, .reason = entry.reason});
        }
    }
    if (const auto it = parsed.searchPaths.find(platformKey()); it != parsed.searchPaths.end()) {
        for (const std::string& folder : it->second) {
            catalog.searchPaths.push_back(resolved(folder, directory_));
        }
    }
    if (parsed.workRoot) {
        catalog.workRoot = resolved(*parsed.workRoot, directory_);
    }
    return catalog;
}

std::optional<ExternalTool> ExternalToolStore::load(std::string_view name,
                                                    DiagnosticLog& log) const {
    const ExternalToolCatalog catalog = read(log);
    for (const ExternalTool& tool : catalog.tools) {
        if (presetNamesEqual(tool.name, name)) {
            return tool;
        }
    }
    for (const UnusableExternalTool& tool : catalog.unusable) {
        if (presetNamesEqual(tool.name, name)) {
            throw ExternalToolError(ExternalToolProblem::Unusable,
                                    "the tool '" + tool.name + "' in " + file().string() +
                                        " cannot be used by this arraw: " + tool.reason);
        }
    }
    return std::nullopt;
}

void ExternalToolStore::save(const ExternalTool& tool, std::string_view replacing) {
    const auto name = normalizedPresetName(tool.name);
    if (!name) {
        throw ExternalToolError(ExternalToolProblem::InvalidTool,
                                "a tool name has 1 to 64 characters and no control characters");
    }
    refuseBuiltIn(*name);
    ExternalTool clean = tool;
    clean.name = *name;
    clean.builtIn = false;
    clean.shadowed = false;
    if (const auto problems = validateTool(clean); !problems.empty()) {
        throw ExternalToolError(ExternalToolProblem::InvalidTool, problems.front());
    }
    if (!replacing.empty()) {
        refuseBuiltIn(replacing);
    }
    change(directory_, [&](ParsedTools& parsed) {
        if (!replacing.empty()) {
            ToolEntry* old = findEntry(parsed, replacing);
            if (old == nullptr) {
                throw ExternalToolError(ExternalToolProblem::NotFound,
                                        "there is no tool '" + std::string(replacing) + "' in " +
                                            file().string());
            }
            if (!old->tool) {
                throw ExternalToolError(ExternalToolProblem::Unusable,
                                        "the tool '" + old->name + "' in " + file().string() +
                                            " cannot be used by this arraw (" + old->reason +
                                            "), so it is not replaced; remove it first");
            }
            for (const ToolEntry& other : parsed.entries) {
                if (&other != old && presetNamesEqual(other.name, *name)) {
                    throw ExternalToolError(ExternalToolProblem::NameTaken,
                                            "a tool named '" + other.name + "' already exists");
                }
            }
            *old = toolEntry(clean, old);
            return;
        }
        if (ToolEntry* existing = findEntry(parsed, *name)) {
            if (!existing->tool) {
                throw ExternalToolError(ExternalToolProblem::Unusable,
                                        "the tool '" + existing->name + "' in " + file().string() +
                                            " cannot be used by this arraw (" + existing->reason +
                                            "), so it is not replaced; remove it first");
            }
            *existing = toolEntry(clean, existing);
        } else {
            parsed.entries.push_back(toolEntry(clean, nullptr));
        }
    });
}

void ExternalToolStore::remove(std::string_view name) {
    change(directory_, [&](ParsedTools& parsed) {
        ToolEntry* entry = findEntry(parsed, name);
        if (entry == nullptr) {
            refuseBuiltIn(name);
            throw ExternalToolError(ExternalToolProblem::NotFound, "there is no tool '" +
                                                                       std::string(name) + "' in " +
                                                                       file().string());
        }
        parsed.entries.erase(parsed.entries.begin() + (entry - parsed.entries.data()));
    });
}

std::filesystem::path ExternalToolStore::setAside() {
    const fs::path source = file();
    std::error_code error;
    if (!fs::exists(source, error)) {
        throw ExternalToolError(ExternalToolProblem::NotFound,
                                "there is no tools file at " + source.string());
    }
    const ConfigFileLock lock(source);
    if (lock.status() != ConfigFileLock::Status::Held) {
        throw ExternalToolError(lock.status() == ConfigFileLock::Status::Busy
                                    ? ExternalToolProblem::Busy
                                    : ExternalToolProblem::WriteFailed,
                                "cannot lock " + source.string() + " to set it aside");
    }
    // Under the lock, only a file that is unreadable now may go (ADR 054 section 6): not one a
    // newer arraw wrote, and not one that was mended since the caller looked.
    const ParsedTools current = readFile(source, discardedDiagnostics());
    if (current.state == ExportPresetFileState::Missing) {
        throw ExternalToolError(ExternalToolProblem::NotFound,
                                "there is no tools file at " + source.string());
    }
    if (current.state != ExportPresetFileState::Unreadable) {
        const bool newer = current.state == ExportPresetFileState::Newer;
        throw ExternalToolError(newer ? ExternalToolProblem::NewerFile
                                      : ExternalToolProblem::NotUnreadable,
                                source.string() + (newer ? " was written by a newer arraw, so it "
                                                           "is not set aside"
                                                         : " can be read, so it is not set aside"));
    }
    const std::string stamp =
        QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")).toStdString();
    fs::path target;
    for (int n = 1;; ++n) {
        target = directory_ / ("external-tools.unreadable-" + stamp +
                               (n == 1 ? "" : "-" + std::to_string(n)) + ".json");
        if (!fs::exists(target, error)) {
            break;
        }
    }
    fs::rename(source, target, error);
    if (error) {
        throw ExternalToolError(ExternalToolProblem::WriteFailed,
                                "cannot move " + source.string() + ": " + error.message());
    }
    return target;
}

} // namespace arraw
