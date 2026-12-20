#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace arraw {

/// @brief Form in which a tool receives the frames of a run.
enum class FrameMode {
    Original,       ///< Each shot's primary file, unchanged.
    IgnoreSettings, ///< Rendered from the shot's default state, sidecar not read.
    ApplySettings,  ///< Rendered with all of the shot's own develop settings.
    Linear,         ///< Linear camera-space TIFF; the result is a linear DNG.
};

/// @brief Gives the token a mode is stored and typed as.
/// @param mode Frame mode.
/// @return "original", "ignore-settings", "apply-settings" or "linear".
[[nodiscard]] std::string_view tokenOf(FrameMode mode);

/// @brief Reads a frame mode from its token.
/// @param token Text as given by ::arraw::tokenOf.
/// @return The mode, or nothing for an unknown token.
[[nodiscard]] std::optional<FrameMode> parseFrameMode(std::string_view token);

/// @brief What a tool is for, which sets how many frames it needs.
enum class ExternalToolKind {
    Panorama,   ///< Stitches overlapping frames.
    FocusStack, ///< Merges frames focused at different distances.
    Custom,     ///< Anything the user configured.
};

/// @brief Gives the fewest frames a kind of tool can run on.
/// @param kind Kind of tool.
/// @return Two for a panorama or a focus stack, one for a custom tool.
[[nodiscard]] int minimumFrames(ExternalToolKind kind);

/// @brief One program run of a tool.
struct ToolStep {
    /// @brief Program followed by its arguments, with placeholders (see ::arraw::expandStep).
    ///
    /// The first element, the program, must be plain text without placeholders (`{{` and `}}`
    /// are allowed).
    std::vector<std::string> argv;
};

/// @brief External program chain that merges or edits the frames of a run.
struct ExternalTool {
    /// @brief Name the tool is listed and run by.
    std::string name;

    /// @brief What the tool is for.
    ExternalToolKind kind = ExternalToolKind::Custom;

    /// @brief Program runs, in order, in the working folder.
    std::vector<ToolStep> steps;

    /// @brief Text appended to the first source's stem to name the result, e.g. "-pano".
    std::string resultSuffix;

    /// @brief Extension of the result in the modes other than linear, without the dot.
    std::string resultExtension = "tif";

    /// @brief Mode a run uses unless it picks another accepted one.
    FrameMode defaultMode = FrameMode::ApplySettings;

    /// @brief Modes a run may use.
    std::vector<FrameMode> modes = {FrameMode::ApplySettings};

    /// @brief Bits per sample of linear frames: 16 or 32 (float).
    int linearDepth = 32;

    /// @brief Whether the tool is defined in code rather than in the user's file.
    bool builtIn = false;
};

/// @brief Gives the tools defined in code: the Hugin panorama and the focus stack.
///
/// Both take linear frames only, and write a result to `{output}`.
/// @return The built-in tools, valid by ::arraw::validateTool.
[[nodiscard]] const std::vector<ExternalTool>& builtInExternalTools();

/// @brief Values the placeholders of a step stand for.
struct Placeholders {
    /// @brief Frames, as names relative to the working folder, in order (`{inputs}`).
    std::vector<std::string> inputs;

    /// @brief First frame, relative (`{first}`).
    std::string first;

    /// @brief Name of the tool's result, relative (`{output}`).
    std::string output;

    /// @brief Working folder, absolute (`{workdir}`).
    std::string workdir;
};

/// @brief Function that lists the files of the working folder matching a pattern.
///
/// Called with the text after `{files:`, relative to the working folder.
using FileLister = std::function<std::vector<std::string>(std::string_view pattern)>;

/// @brief Tells whether a name matches a pattern in which `*` stands for any run of characters.
/// @param pattern Pattern; every other character stands for itself.
/// @param name File name.
[[nodiscard]] bool patternMatches(std::string_view pattern, std::string_view name);

/// @brief Expands the placeholders of a step.
///
/// `{inputs}` and `{files:PATTERN}` give one argument per name and must be a whole
/// argument; `{first}`, `{output}` and `{workdir}` may sit inside one; `{{` and `}}` give
/// literal braces. The names of `{files:}` come back sorted.
/// @param step Step to expand.
/// @param placeholders Values to put in.
/// @param listFiles Lists the working folder's files for a pattern.
/// @return The program and its arguments.
/// @throws std::invalid_argument for a malformed or unknown placeholder.
/// @throws std::runtime_error when a `{files:}` pattern matches nothing, naming the pattern.
[[nodiscard]] std::vector<std::string>
expandStep(const ToolStep& step, const Placeholders& placeholders, const FileLister& listFiles);

/// @brief Gives the name of the result inside the working folder.
/// @param tool Tool being run.
/// @param mode Mode of the run.
/// @return `result.tif` in linear mode, else `result.<resultExtension>`.
[[nodiscard]] std::string resultName(const ExternalTool& tool, FrameMode mode);

/// @brief Lists what makes a tool unusable.
///
/// Among the rules: the name must be one that ::arraw::normalizedPresetName accepts (not blank,
/// no control characters, at most 64 characters), and no argument may hold a NUL character.
/// @param tool Tool to check.
/// @return One sentence per problem; empty when the tool is valid.
[[nodiscard]] std::vector<std::string> validateTool(const ExternalTool& tool);

/// @brief Where a program of a tool was found.
struct ProgramLocation {
    /// @brief Program as the step runs it, braces unescaped.
    std::string program;

    /// @brief Full path of the executable; empty when it was not found.
    std::filesystem::path path;

    /// @brief Whether the program was found.
    [[nodiscard]] bool found() const {
        return !path.empty();
    }
};

/// @brief Looks up the programs a tool runs.
/// @param tool Tool whose steps to read.
/// @param searchPaths Folders tried first, in order, then `PATH`.
/// @return One entry per distinct program, in the order of the steps. A program that is
///         malformed or holds a placeholder is reported as not found; it does not throw.
[[nodiscard]] std::vector<ProgramLocation>
findPrograms(const ExternalTool& tool, const std::vector<std::filesystem::path>& searchPaths);

/// @brief Reports a character a Windows `cmd` would interpret in an argument.
/// @param argument Expanded argument.
/// @return A sentence naming the argument and the character; nothing when it is safe.
[[nodiscard]] std::optional<std::string> cmdArgumentProblem(std::string_view argument);

} // namespace arraw
