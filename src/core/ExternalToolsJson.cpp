#include "ExternalToolsJson.h"

#include "ExportPresetsJson.h"

#include <ExportPresets.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QString>

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include <utility>

namespace arraw {

namespace {

/// @brief Makes a QString of UTF-8 text.
QString qs(std::string_view text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

/// @brief Makes UTF-8 text of a QString.
std::string utf8(const QString& text) {
    const QByteArray bytes = text.toUtf8();
    return {bytes.constData(), static_cast<std::size_t>(bytes.size())};
}

/// @brief Tells whether text holds only white space.
bool isBlank(std::string_view text) {
    return std::ranges::all_of(text, [](char c) {
        return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
    });
}

/// Platforms whose search paths the file may list.
constexpr const char* platforms[] = {"linux", "windows", "macos"};

/// @brief Gives the token a kind of tool is stored as.
std::string_view tokenOf(ExternalToolKind kind) {
    switch (kind) {
    case ExternalToolKind::Panorama:
        return "panorama";
    case ExternalToolKind::FocusStack:
        return "focus-stack";
    case ExternalToolKind::Custom:
        break;
    }
    return "custom";
}

/// @brief Reads a kind of tool from its token.
std::optional<ExternalToolKind> parseKind(std::string_view token) {
    for (const auto kind :
         {ExternalToolKind::Panorama, ExternalToolKind::FocusStack, ExternalToolKind::Custom}) {
        if (tokenOf(kind) == token) {
            return kind;
        }
    }
    return std::nullopt;
}

/// @brief What decoding one entry gives, with what was wrong.
struct Decoded {
    ExternalTool tool;
    std::string unusable; ///< Reason the entry cannot be used; empty when it can.
};

/// @brief Decoding of one entry, which reports to the log with the entry's name as the prefix.
class EntryReader {
public:
    EntryReader(const QJsonObject& object, const std::string& name, DiagnosticLog& log,
                const std::optional<std::filesystem::path>& subject)
        : object_(object), name_(name), log_(log), subject_(subject) {}

    Decoded read() {
        reportUnknown();
        Decoded result;
        ExternalTool& tool = result.tool;
        tool.name = name_;
        // Frozen for version 1: absent keys read as these, whatever the struct's defaults become.
        tool.kind = ExternalToolKind::Custom;
        tool.modes = {FrameMode::ApplySettings};
        tool.resultExtension = "tif";
        tool.linearDepth = 32;
        // A value of the wrong type makes the tool unusable: running a guess is worse than not
        // running.
        const auto wrong = [&](const char* leaf, const char* expected) {
            result.unusable = std::string("\"") + leaf + "\" must be " + expected;
            return result;
        };
        if (object_.contains("kind")) {
            if (!object_.value("kind").isString()) {
                return wrong("kind", "a word");
            }
            const std::string token = utf8(object_.value("kind").toString());
            const auto kind = parseKind(token);
            if (!kind) {
                result.unusable = "unknown kind '" + token + "'";
                return result;
            }
            tool.kind = *kind;
        }
        for (const auto& [leaf, target] :
             {std::pair<const char*, std::string*>{"suffix", &tool.resultSuffix},
              {"resultExtension", &tool.resultExtension}}) {
            if (object_.contains(leaf)) {
                if (!object_.value(leaf).isString()) {
                    return wrong(leaf, "text");
                }
                *target = utf8(object_.value(leaf).toString());
            }
        }
        if (!readModes(tool, result)) {
            return result;
        }
        if (object_.contains("linearDepth")) {
            const QJsonValue depth = object_.value("linearDepth");
            if (!depth.isDouble() || depth.toDouble() != std::floor(depth.toDouble())) {
                return wrong("linearDepth", "a whole number");
            }
            tool.linearDepth = static_cast<int>(std::clamp(depth.toDouble(), -1.0, 1e6));
        }
        if (!readSteps(tool, result)) {
            return result;
        }
        std::vector<std::string> problems = validateTool(tool);
        if (!problems.empty()) {
            result.unusable = problems.front();
            for (std::size_t i = 1; i < problems.size(); ++i) {
                result.unusable += " " + problems[i];
            }
        }
        return result;
    }

private:
    bool readModes(ExternalTool& tool, Decoded& result) {
        if (object_.contains("modes")) {
            if (!object_.value("modes").isArray()) {
                result.unusable = "\"modes\" must be a list";
                return false;
            }
            tool.modes.clear();
            for (const QJsonValue value : object_.value("modes").toArray()) {
                const auto mode =
                    value.isString() ? parseFrameMode(utf8(value.toString())) : std::nullopt;
                if (!mode) {
                    result.unusable = "unknown mode '" +
                                      (value.isString() ? utf8(value.toString()) : "(not text)") +
                                      "'";
                    return false;
                }
                if (std::ranges::find(tool.modes, *mode) == tool.modes.end()) {
                    tool.modes.push_back(*mode);
                }
            }
        }
        // Absent: the first accepted mode (frozen for version 1).
        tool.defaultMode = tool.modes.empty() ? FrameMode::ApplySettings : tool.modes.front();
        if (object_.contains("defaultMode")) {
            const QJsonValue value = object_.value("defaultMode");
            const auto mode =
                value.isString() ? parseFrameMode(utf8(value.toString())) : std::nullopt;
            if (!mode) {
                result.unusable = "unknown default mode '" +
                                  (value.isString() ? utf8(value.toString()) : "(not text)") + "'";
                return false;
            }
            tool.defaultMode = *mode;
        }
        return true;
    }

    bool readSteps(ExternalTool& tool, Decoded& result) {
        const QJsonValue steps = object_.value("steps");
        if (!steps.isArray()) {
            result.unusable = "\"steps\" must be a list of argument lists";
            return false;
        }
        for (const QJsonValue step : steps.toArray()) {
            if (!step.isArray()) {
                result.unusable = "\"steps\" must be a list of argument lists";
                return false;
            }
            ToolStep decoded;
            for (const QJsonValue argument : step.toArray()) {
                if (!argument.isString()) {
                    result.unusable = "every argument of a step must be text";
                    return false;
                }
                decoded.argv.push_back(utf8(argument.toString()));
            }
            tool.steps.push_back(std::move(decoded));
        }
        return true;
    }

    void reportUnknown() {
        static const std::set<std::string> known{
            "name",  "kind",        "suffix",      "resultExtension",
            "modes", "defaultMode", "linearDepth", "steps"};
        for (auto it = object_.begin(); it != object_.end(); ++it) {
            const std::string leaf = utf8(it.key());
            if (!known.contains(leaf)) {
                log_.record({.notice = Notice::SettingUnknown,
                             .severity = Severity::Warning,
                             .subject = subject_,
                             .values = {name_ + "." + leaf}});
            }
        }
    }

    const QJsonObject& object_;
    const std::string& name_;
    DiagnosticLog& log_;
    const std::optional<std::filesystem::path>& subject_;
};

/// @brief Makes the JSON object that holds a tool, laid over the keys of a previous one.
QJsonObject encode(const ExternalTool& tool, QJsonObject object) {
    object["name"] = qs(tool.name);
    object["kind"] = qs(tokenOf(tool.kind));
    object["suffix"] = qs(tool.resultSuffix);
    object["resultExtension"] = qs(tool.resultExtension);
    QJsonArray modes;
    for (const FrameMode mode : tool.modes) {
        modes.append(qs(tokenOf(mode)));
    }
    object["modes"] = modes;
    object["defaultMode"] = qs(tokenOf(tool.defaultMode));
    object["linearDepth"] = tool.linearDepth;
    QJsonArray steps;
    for (const ToolStep& step : tool.steps) {
        QJsonArray argv;
        for (const std::string& argument : step.argv) {
            argv.append(qs(argument));
        }
        steps.append(argv);
    }
    object["steps"] = steps;
    return object;
}

/// @brief Reads the `searchPaths` object into the parsed file, reporting what it cannot use.
void readSearchPaths(const QJsonValue& value, ParsedTools& parsed, DiagnosticLog& log,
                     const std::optional<std::filesystem::path>& subject) {
    const auto malformed = [&](const std::string& key, const char* expected) {
        log.record({.notice = Notice::SettingMalformed,
                    .severity = Severity::Warning,
                    .subject = subject,
                    .values = {key, std::string(expected)}});
    };
    if (!value.isObject()) {
        malformed("searchPaths", "an object");
        parsed.others["searchPaths"] = value;
        return;
    }
    const QJsonObject object = value.toObject();
    for (auto it = object.begin(); it != object.end(); ++it) {
        const std::string platform = utf8(it.key());
        if (std::ranges::find(platforms, platform) == std::end(platforms)) {
            parsed.otherSearchPaths[it.key()] = it.value();
            log.record({.notice = Notice::SettingUnknown,
                        .severity = Severity::Warning,
                        .subject = subject,
                        .values = {"searchPaths." + platform}});
            continue;
        }
        const std::string key = "searchPaths." + platform;
        std::vector<std::string> folders;
        bool valid = it.value().isArray();
        if (valid) {
            for (const QJsonValue folder : it.value().toArray()) {
                if (!folder.isString() || folder.toString().isEmpty()) {
                    valid = false;
                    break;
                }
                folders.push_back(utf8(folder.toString()));
            }
        }
        if (!valid) {
            // The whole list is ignored but kept as read.
            malformed(key, "a list of folders");
            parsed.otherSearchPaths[it.key()] = it.value();
            continue;
        }
        parsed.searchPaths[platform] = std::move(folders);
    }
}

} // namespace

/// @brief Orders entries by folded name; nameless ones last.
///
/// Names that fold alike compare equal, so a stable sort keeps their file order and the first stays
/// the one that is used.
bool entryBefore(const ToolEntry& a, const ToolEntry& b) {
    const std::string fa = foldedPresetName(a.name);
    const std::string fb = foldedPresetName(b.name);
    if (fa.empty() != fb.empty()) {
        return fb.empty();
    }
    return fa < fb;
}

ToolEntry toolEntry(const ExternalTool& tool, const ToolEntry* previous) {
    const auto name = normalizedPresetName(tool.name);
    if (!name) {
        throw std::invalid_argument("the tool name is not valid");
    }
    ExternalTool clean = tool;
    clean.name = *name;
    clean.builtIn = false;
    if (const auto problems = validateTool(clean); !problems.empty()) {
        throw std::invalid_argument(problems.front());
    }
    ToolEntry entry;
    QJsonObject base;
    if (previous != nullptr && previous->raw.isObject()) {
        base = previous->raw.toObject();
    }
    entry.raw = encode(clean, base);
    entry.name = *name;
    entry.tool = std::move(clean);
    return entry;
}

std::string externalToolToJson(const ExternalTool& tool) {
    const ToolEntry entry = toolEntry(tool, nullptr);
    return utf8(
        QString::fromUtf8(QJsonDocument(entry.raw.toObject()).toJson(QJsonDocument::Indented)));
}

ParsedTools readExternalTools(std::string_view text, DiagnosticLog& log,
                              const std::optional<std::filesystem::path>& subject) {
    ParsedTools parsed;
    const auto unreadable = [&](std::string reason) {
        parsed.state = ExportPresetFileState::Unreadable;
        parsed.problem = std::move(reason);
        parsed.entries.clear();
        parsed.searchPaths.clear();
        parsed.otherSearchPaths = {};
        parsed.workRoot.reset();
        parsed.others = {};
        log.record({.notice = Notice::ExternalToolsUnreadable,
                    .severity = Severity::Error,
                    .subject = subject,
                    .values = {parsed.problem}});
        return parsed;
    };
    if (text.size() > maxToolsFileSize) {
        return unreadable("the file is larger than 1 MiB");
    }
    if (isBlank(text)) {
        return parsed;
    }
    QJsonParseError error;
    const QJsonDocument document = QJsonDocument::fromJson(
        QByteArray(text.data(), static_cast<qsizetype>(text.size())), &error);
    if (error.error != QJsonParseError::NoError) {
        return unreadable("it is not JSON (" + utf8(error.errorString()) + ")");
    }
    if (!document.isObject()) {
        return unreadable("it is not a JSON object");
    }
    const QJsonObject root = document.object();
    if (root.value("arraw") != QJsonValue(QStringLiteral("external-tools"))) {
        return unreadable("it is not an external tools file (\"arraw\" is not \"external-tools\")");
    }
    const QJsonValue version = root.value("version");
    if (!version.isDouble() || version.toDouble() < 1 ||
        version.toDouble() != std::floor(version.toDouble()) || version.toDouble() > 1e9) {
        return unreadable("it has no integer \"version\" of at least 1");
    }
    if (root.contains("tools") && !root.value("tools").isArray()) {
        return unreadable("\"tools\" is not a list");
    }
    parsed.version = static_cast<int>(version.toDouble());
    if (parsed.version > externalToolsVersion) {
        parsed.state = ExportPresetFileState::Newer;
        log.record({.notice = Notice::NewerSettingsVersion,
                    .severity = Severity::Warning,
                    .subject = subject,
                    .values = {version.toDouble(), static_cast<double>(externalToolsVersion)}});
    }
    for (auto it = root.begin(); it != root.end(); ++it) {
        const std::string key = utf8(it.key());
        if (key == "searchPaths") {
            readSearchPaths(it.value(), parsed, log, subject);
        } else if (key == "workRoot") {
            if (it.value().isString() && !it.value().toString().isEmpty()) {
                parsed.workRoot = utf8(it.value().toString());
            } else {
                parsed.others[it.key()] = it.value();
                log.record({.notice = Notice::SettingMalformed,
                            .severity = Severity::Warning,
                            .subject = subject,
                            .values = {key, std::string("a folder")}});
            }
        } else if (key != "arraw" && key != "version" && key != "tools") {
            parsed.others[it.key()] = it.value();
            log.record({.notice = Notice::SettingUnknown,
                        .severity = Severity::Warning,
                        .subject = subject,
                        .values = {key}});
        }
    }

    std::set<std::string> taken;
    for (const QJsonValue entryValue : root.value("tools").toArray()) {
        ToolEntry entry;
        entry.raw = entryValue;
        const auto fail = [&](std::string reason) {
            entry.tool.reset();
            entry.reason = std::move(reason);
            log.record({.notice = Notice::ExternalToolUnusable,
                        .severity = Severity::Warning,
                        .subject = subject,
                        .values = {entry.name, entry.reason}});
            parsed.entries.push_back(std::move(entry));
        };
        if (!entryValue.isObject()) {
            fail("it is not an object");
            continue;
        }
        const QJsonObject object = entryValue.toObject();
        if (object.value("name").isString()) {
            entry.name = utf8(object.value("name").toString());
        }
        const auto name =
            object.value("name").isString() ? normalizedPresetName(entry.name) : std::nullopt;
        if (!name) {
            fail("its name is missing or not valid");
            continue;
        }
        entry.name = *name;
        if (!taken.insert(foldedPresetName(*name)).second) {
            fail("duplicate name");
            continue;
        }
        Decoded decoded = EntryReader(object, entry.name, log, subject).read();
        if (!decoded.unusable.empty()) {
            fail(decoded.unusable);
            continue;
        }
        entry.tool = std::move(decoded.tool);
        parsed.entries.push_back(std::move(entry));
    }
    return parsed;
}

std::string writeExternalTools(const ParsedTools& parsed) {
    ParsedTools sortedOrder = parsed;
    std::ranges::stable_sort(sortedOrder.entries, entryBefore);
    QJsonArray list;
    for (const ToolEntry& entry : sortedOrder.entries) {
        if (entry.tool) {
            list.append(encode(*entry.tool, entry.raw.toObject()));
        } else {
            list.append(entry.raw);
        }
    }
    QJsonObject root = parsed.others;
    root["arraw"] = "external-tools";
    root["version"] = externalToolsVersion;
    QJsonObject searchPaths = parsed.otherSearchPaths;
    for (const auto& [platform, folders] : parsed.searchPaths) {
        QJsonArray array;
        for (const std::string& folder : folders) {
            array.append(qs(folder));
        }
        searchPaths[qs(platform)] = array;
    }
    if (!searchPaths.isEmpty()) {
        root["searchPaths"] = searchPaths;
    }
    if (parsed.workRoot) {
        root["workRoot"] = qs(*parsed.workRoot);
    }
    root["tools"] = list;
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    return {bytes.constData(), static_cast<std::size_t>(bytes.size())};
}

} // namespace arraw
