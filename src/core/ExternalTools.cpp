#include <ExportPresets.h>
#include <ExternalTools.h>

#include <QByteArray>
#include <QStandardPaths>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <stdexcept>
#include <utility>

namespace arraw {

namespace {

constexpr std::array<std::pair<FrameMode, std::string_view>, 4> kModeTokens{{
    {FrameMode::Original, "original"},
    {FrameMode::IgnoreSettings, "ignore-settings"},
    {FrameMode::ApplySettings, "apply-settings"},
    {FrameMode::Linear, "linear"},
}};

/// @brief Part of an argument: literal text or a placeholder.
struct Segment {
    enum class Kind { Literal, Inputs, First, Output, Workdir, Files };

    Kind kind = Kind::Literal;
    std::string text; ///< The literal, or the pattern of `{files:}`.

    [[nodiscard]] bool isList() const {
        return kind == Kind::Inputs || kind == Kind::Files;
    }
};

/// @brief Splits an argument into literals and placeholders.
/// @throws std::invalid_argument for a lone brace, an unknown placeholder or a bad pattern.
std::vector<Segment> parseArgument(std::string_view argument) {
    std::vector<Segment> segments;
    std::string literal;
    const auto flush = [&] {
        if (!literal.empty()) {
            segments.push_back({Segment::Kind::Literal, std::move(literal)});
            literal.clear();
        }
    };
    for (std::size_t i = 0; i < argument.size(); ++i) {
        const char c = argument[i];
        if (c == '}') {
            if (i + 1 < argument.size() && argument[i + 1] == '}') {
                literal += '}';
                ++i;
                continue;
            }
            throw std::invalid_argument("a lone '}' in \"" + std::string(argument) +
                                        "\" (write '}}' for a brace)");
        }
        if (c != '{') {
            literal += c;
            continue;
        }
        if (i + 1 < argument.size() && argument[i + 1] == '{') {
            literal += '{';
            ++i;
            continue;
        }
        const std::size_t close = argument.find('}', i);
        if (close == std::string_view::npos) {
            throw std::invalid_argument("a lone '{' in \"" + std::string(argument) +
                                        "\" (write '{{' for a brace)");
        }
        const std::string_view name = argument.substr(i + 1, close - i - 1);
        flush();
        if (name == "inputs") {
            segments.push_back({Segment::Kind::Inputs, {}});
        } else if (name == "first") {
            segments.push_back({Segment::Kind::First, {}});
        } else if (name == "output") {
            segments.push_back({Segment::Kind::Output, {}});
        } else if (name == "workdir") {
            segments.push_back({Segment::Kind::Workdir, {}});
        } else if (name.starts_with("files:")) {
            const std::string_view pattern = name.substr(6);
            if (pattern.empty() || pattern.find_first_of("/\\{") != std::string_view::npos) {
                throw std::invalid_argument("the pattern of {" + std::string(name) +
                                            "} must be a non-empty file name pattern");
            }
            segments.push_back({Segment::Kind::Files, std::string(pattern)});
        } else {
            throw std::invalid_argument("unknown placeholder {" + std::string(name) + "}");
        }
        i = close;
    }
    flush();
    return segments;
}

/// @brief Tells whether a suffix or an extension is made of file name characters only.
bool safeNamePart(std::string_view text, bool allowDash) {
    return std::ranges::all_of(text, [&](char c) {
        const auto u = static_cast<unsigned char>(c);
        return std::isalnum(u) != 0 || c == '_' || (allowDash && (c == '-' || c == '.')) ||
               u >= 0x80;
    });
}

/// @brief Gives the text of a program that is one literal, braces unescaped.
/// @return The text; nothing when the program is malformed or holds a placeholder.
std::optional<std::string> literalProgram(const std::string& program) {
    try {
        const std::vector<Segment> segments = parseArgument(program);
        if (segments.size() == 1 && segments.front().kind == Segment::Kind::Literal) {
            return segments.front().text;
        }
    } catch (const std::invalid_argument&) {
    }
    return std::nullopt;
}

} // namespace

std::string_view tokenOf(FrameMode mode) {
    for (const auto& [value, token] : kModeTokens) {
        if (value == mode) {
            return token;
        }
    }
    return "apply-settings";
}

std::optional<FrameMode> parseFrameMode(std::string_view token) {
    for (const auto& [value, name] : kModeTokens) {
        if (name == token) {
            return value;
        }
    }
    return std::nullopt;
}

int minimumFrames(ExternalToolKind kind) {
    return kind == ExternalToolKind::Custom ? 1 : 2;
}

const std::vector<ExternalTool>& builtInExternalTools() {
    static const std::vector<ExternalTool> tools = [] {
        const auto step = [](std::vector<std::string> argv) { return ToolStep{std::move(argv)}; };

        ExternalTool pano;
        pano.name = "hugin-panorama";
        pano.kind = ExternalToolKind::Panorama;
        pano.resultSuffix = "-pano";
        pano.steps = {
            step({"pto_gen", "-o", "project.pto", "{inputs}"}),
            step({"cpfind", "--multirow", "-o", "project.pto", "project.pto"}),
            step({"cpclean", "-o", "project.pto", "project.pto"}),
            step({"autooptimiser", "-p", "-l", "-s", "-o", "project.pto", "project.pto"}),
            step({"pano_modify", "--canvas=AUTO", "--crop=AUTO", "-o", "project.pto",
                  "project.pto"}),
            step({"nona", "-r", "hdr", "-m", "TIFF_m", "-o", "remapped", "project.pto"}),
            step({"enblend", "--blend-colorspace=identity", "-o", "{output}",
                  "{files:remapped*.tif}"}),
        };

        ExternalTool stack;
        stack.name = "enfuse-focus-stack";
        stack.kind = ExternalToolKind::FocusStack;
        stack.resultSuffix = "-stack";
        stack.steps = {
            step({"align_image_stack", "-l", "-m", "-a", "aligned_", "{inputs}"}),
            step({"enfuse", "--blend-colorspace=identity", "--exposure-weight=0",
                  "--saturation-weight=0", "--contrast-weight=1", "--contrast-edge-scale=0.3",
                  "--hard-mask", "-o", "{output}", "{files:aligned_*.tif}"}),
        };

        std::vector<ExternalTool> result{std::move(pano), std::move(stack)};
        for (ExternalTool& tool : result) {
            tool.defaultMode = FrameMode::Linear;
            tool.modes = {FrameMode::Linear};
            tool.linearDepth = 32;
            tool.builtIn = true;
        }
        return result;
    }();
    return tools;
}

bool patternMatches(std::string_view pattern, std::string_view name) {
    // Iterative wildcard match with backtracking to the last '*'.
    std::size_t p = 0;
    std::size_t n = 0;
    std::size_t star = std::string_view::npos;
    std::size_t resume = 0;
    while (n < name.size()) {
        if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            resume = n;
        } else if (p < pattern.size() && pattern[p] == name[n]) {
            ++p;
            ++n;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            n = ++resume;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') {
        ++p;
    }
    return p == pattern.size();
}

std::vector<std::string> expandStep(const ToolStep& step, const Placeholders& placeholders,
                                    const FileLister& listFiles) {
    std::vector<std::string> result;
    for (const std::string& argument : step.argv) {
        const std::vector<Segment> segments = parseArgument(argument);
        const bool hasList = std::ranges::any_of(segments, &Segment::isList);
        if (hasList && segments.size() != 1) {
            throw std::invalid_argument("a list placeholder must be a whole argument: \"" +
                                        argument + "\"");
        }
        if (hasList) {
            const Segment& segment = segments.front();
            if (segment.kind == Segment::Kind::Inputs) {
                result.insert(result.end(), placeholders.inputs.begin(), placeholders.inputs.end());
                continue;
            }
            std::vector<std::string> names =
                listFiles ? listFiles(segment.text) : std::vector<std::string>{};
            if (names.empty()) {
                throw std::runtime_error("no file matches {files:" + segment.text + "}");
            }
            std::ranges::sort(names);
            result.insert(result.end(), names.begin(), names.end());
            continue;
        }
        std::string text;
        for (const Segment& segment : segments) {
            switch (segment.kind) {
            case Segment::Kind::Literal:
                text += segment.text;
                break;
            case Segment::Kind::First:
                text += placeholders.first;
                break;
            case Segment::Kind::Output:
                text += placeholders.output;
                break;
            case Segment::Kind::Workdir:
                text += placeholders.workdir;
                break;
            case Segment::Kind::Inputs:
            case Segment::Kind::Files:
                break; // Lists are handled above.
            }
        }
        result.push_back(std::move(text));
    }
    return result;
}

std::string resultName(const ExternalTool& tool, FrameMode mode) {
    return mode == FrameMode::Linear ? "result.tif" : "result." + tool.resultExtension;
}

std::vector<std::string> validateTool(const ExternalTool& tool) {
    std::vector<std::string> problems;
    if (tool.name.empty()) {
        problems.emplace_back("The tool has no name.");
    } else if (!normalizedPresetName(tool.name)) {
        problems.emplace_back("The tool name must not be blank, must not hold control characters "
                              "and must be at most 64 characters long.");
    }
    if (tool.steps.empty()) {
        problems.emplace_back("The tool has no steps.");
    }
    bool hasOutput = false;
    for (std::size_t i = 0; i < tool.steps.size(); ++i) {
        const std::string where = "Step " + std::to_string(i + 1) + ": ";
        const auto& argv = tool.steps[i].argv;
        if (argv.empty() || argv.front().empty()) {
            problems.push_back(where + "no program.");
            continue;
        }
        for (std::size_t a = 0; a < argv.size(); ++a) {
            if (argv[a].find('\0') != std::string::npos) {
                problems.push_back(where + "an argument holds a NUL character.");
                continue;
            }
            try {
                const std::vector<Segment> segments = parseArgument(argv[a]);
                const bool hasList = std::ranges::any_of(segments, &Segment::isList);
                if (hasList && segments.size() != 1) {
                    problems.push_back(where + "a list placeholder must be a whole argument: \"" +
                                       argv[a] + "\".");
                }
                if (a == 0 && !literalProgram(argv[a])) {
                    problems.push_back(where + "the program must be plain text.");
                }
                hasOutput = hasOutput || std::ranges::any_of(segments, [](const Segment& s) {
                                return s.kind == Segment::Kind::Output;
                            });
            } catch (const std::invalid_argument& error) {
                problems.push_back(where + error.what() + ".");
            }
        }
    }
    if (!tool.steps.empty() && !hasOutput) {
        problems.emplace_back("No step writes {output}.");
    }
    if (tool.resultSuffix.empty() || !safeNamePart(tool.resultSuffix, true)) {
        problems.push_back("The result suffix \"" + tool.resultSuffix +
                           "\" must be non-empty and made of letters, digits, '-', '_', '.' and "
                           "non-ASCII characters.");
    }
    if (tool.resultExtension.empty() || !safeNamePart(tool.resultExtension, false)) {
        problems.push_back(
            "The result extension \"" + tool.resultExtension +
            "\" must be non-empty and made of letters, digits, '_' and non-ASCII characters.");
    }
    if (std::ranges::equal(tool.resultExtension, std::string_view("xmp"), [](char a, char b) {
            return std::tolower(static_cast<unsigned char>(a)) == b;
        })) {
        problems.emplace_back("The result extension \"xmp\" is the sidecar's extension.");
    }
    if (tool.modes.empty()) {
        problems.emplace_back("The tool accepts no mode.");
    } else if (std::ranges::find(tool.modes, tool.defaultMode) == tool.modes.end()) {
        problems.push_back("The default mode \"" + std::string(tokenOf(tool.defaultMode)) +
                           "\" is not among the accepted modes.");
    }
    if (tool.linearDepth != 16 && tool.linearDepth != 32) {
        problems.emplace_back("The linear depth must be 16 or 32.");
    }
    return problems;
}

std::vector<ProgramLocation> findPrograms(const ExternalTool& tool,
                                          const std::vector<std::filesystem::path>& searchPaths) {
    QStringList folders;
    for (const auto& folder : searchPaths) {
        folders.push_back(QString::fromUtf8(folder.u8string().c_str()));
    }
    std::vector<ProgramLocation> result;
    for (const ToolStep& step : tool.steps) {
        if (step.argv.empty() || step.argv.front().empty()) {
            continue; // validateTool reports it.
        }
        const std::optional<std::string> literal = literalProgram(step.argv.front());
        const std::string& name = literal ? *literal : step.argv.front();
        if (std::ranges::any_of(result,
                                [&](const ProgramLocation& l) { return l.program == name; })) {
            continue;
        }
        ProgramLocation location;
        location.program = name;
        if (!literal) {
            result.push_back(std::move(location));
            continue;
        }
        const QString program = QString::fromUtf8(name.c_str());
        QString found;
        if (!folders.isEmpty()) {
            found = QStandardPaths::findExecutable(program, folders);
        }
        if (found.isEmpty()) {
            found = QStandardPaths::findExecutable(program);
        }
        if (!found.isEmpty()) {
            const QByteArray utf8 = found.toUtf8();
            location.path = std::filesystem::path(std::u8string(utf8.cbegin(), utf8.cend()));
        }
        result.push_back(std::move(location));
    }
    return result;
}

std::optional<std::string> cmdArgumentProblem(std::string_view argument) {
    for (const char c : argument) {
        const bool bad = std::string_view("%^&|<>\"!\r\n").find(c) != std::string_view::npos;
        if (bad) {
            const std::string shown = c == '\r'   ? "a carriage return"
                                      : c == '\n' ? "a newline"
                                                  : std::string("'") + c + "'";
            return "The argument \"" + std::string(argument) + "\" holds " + shown +
                   ", which cmd.exe would interpret.";
        }
    }
    return std::nullopt;
}

} // namespace arraw
