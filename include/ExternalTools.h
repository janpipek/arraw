#pragma once

#include <Diagnostics.h>
#include <ExportPresets.h>

#include <filesystem>
#include <functional>
#include <optional>
#include <stdexcept>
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

    /// Whether it is a tool of the file whose name a built-in also has: listed, but the built-in
    /// is the one found by name. Set by ::arraw::ExternalToolStore::read.
    bool shadowed = false;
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

/// @brief A tool in the file that this arraw cannot use.
///
/// Kept in the file as it is, so that a newer arraw's tool survives an older one's edit.
struct UnusableExternalTool {
    std::string name;   ///< Its name as written, empty when it has none.
    std::string reason; ///< Why it cannot be used, as a phrase.
};

/// @brief What reading the tools file gave: the tools, and the settings of this platform.
struct ExternalToolCatalog {
    std::vector<ExternalTool> tools; ///< Usable tools: the built-in ones, then the file's
                                     ///< (shadowed ones flagged) by folded name.
    std::vector<UnusableExternalTool> unusable; ///< Entries this arraw cannot use.

    /// Folders to look for programs in before `PATH`, for the platform this is built for. A
    /// relative folder is taken relative to the configuration directory; `~` and environment
    /// variables are not expanded.
    std::vector<std::filesystem::path> searchPaths;

    /// Folder to make working folders in, when the file sets one; relative to the configuration
    /// directory when it is not absolute; `~` and environment variables are not expanded.
    std::optional<std::filesystem::path> workRoot;

    ExportPresetFileState state = ExportPresetFileState::Missing; ///< What the file is.
    int version = 0;     ///< Version the file declares; 0 when there is no file.
    std::string problem; ///< Why the file is unreadable; empty otherwise.
};

/// @brief Why a change to the tools did not happen.
enum class ExternalToolProblem {
    InvalidTool,    ///< The tool fails ::arraw::validateTool, or its name is not valid.
    NotFound,       ///< No tool has the name, or there is no file.
    Unusable,       ///< The tool is one this arraw cannot use, so it is not replaced.
    NewerFile,      ///< A newer arraw wrote the file, so it is never written.
    UnreadableFile, ///< The file cannot be read, so it is never written over.
    Busy,           ///< Another process is changing the file and did not finish in time.
    WriteFailed,    ///< The file or its directory could not be written; the old file stays.
    BuiltIn,        ///< The name is a built-in tool's, which cannot be changed.
    NameTaken,      ///< A rename would take the name of another tool of the file.
    NotUnreadable,  ///< The file can be read, so it is not set aside: only an unreadable one is.
};

/// @brief A change to the tools that could not be made.
///
/// `what()` is a sentence for the user; it names the file when the file is the cause.
class ExternalToolError : public std::runtime_error {
public:
    /// @brief Makes an error.
    /// @param problem Why the change did not happen.
    /// @param message A sentence for the user.
    ExternalToolError(ExternalToolProblem problem, const std::string& message)
        : std::runtime_error(message), problem_(problem) {}

    /// @brief Gives the cause, so that a caller can react to it.
    [[nodiscard]] ExternalToolProblem problem() const noexcept {
        return problem_;
    }

private:
    ExternalToolProblem problem_;
};

/// @brief The external tools file of one directory, read and changed safely.
///
/// Works like ::arraw::ExportPresetStore: reading takes no lock and never creates anything;
/// each change (save, remove, setAside) takes a lock file, re-reads the file, applies the one
/// change and replaces the file atomically. A newer or unreadable file is never written, and
/// neither are the built-in tools.
class ExternalToolStore {
public:
    /// @brief Makes a store for a configuration directory.
    /// @param directory Where the tools file lives; it need not exist.
    explicit ExternalToolStore(std::filesystem::path directory);

    /// @brief Makes the store of ::arraw::configDirectory.
    /// @throws std::runtime_error if there is no configuration directory.
    [[nodiscard]] static ExternalToolStore standard();

    /// @brief Gives the path of the tools file, which may not exist.
    [[nodiscard]] std::filesystem::path file() const;

    /// @brief Reads the catalog: built-in tools, then the file's.
    ///
    /// Never throws for the file's content: a file that cannot be read gives an empty file part
    /// and the state Unreadable. A tool of the file that has a built-in's name is listed with
    /// `shadowed` set.
    /// @param log Where to report problems of the file.
    [[nodiscard]] ExternalToolCatalog read(DiagnosticLog& log = discardedDiagnostics()) const;

    /// @brief Finds a tool by name, case-insensitively; a built-in wins over a shadowed one.
    /// @param name Name to look for.
    /// @param log Where to report problems of the file.
    /// @return The tool, or nothing when there is none.
    /// @throws ExternalToolError (Unusable) if the name is that of a tool this arraw cannot use.
    [[nodiscard]] std::optional<ExternalTool>
    load(std::string_view name, DiagnosticLog& log = discardedDiagnostics()) const;

    /// @brief Adds a tool, or replaces the one whose name folds alike, taking the new spelling.
    ///
    /// With `replacing` the call is a rename in one change: under the one lock, the entry whose
    /// name folds alike to `replacing` takes the tool, keeping its position and its unknown keys.
    /// @param tool Tool to write.
    /// @param replacing Name of the entry to replace, or empty to add or replace by `tool.name`.
    /// @throws ExternalToolError InvalidTool, BuiltIn, Unusable, NewerFile, UnreadableFile, Busy
    /// or WriteFailed; with `replacing` also NotFound (no such entry) and NameTaken (the new
    /// name folds alike to another entry).
    void save(const ExternalTool& tool, std::string_view replacing = {});

    /// @brief Removes a tool, usable or not.
    ///
    /// A built-in cannot be removed (BuiltIn), but a tool of the file that shadows one can. Only
    /// the first entry whose name folds alike is removed, so a later duplicate in a hand-written
    /// file then becomes the one used.
    /// @throws ExternalToolError NotFound, BuiltIn, NewerFile, UnreadableFile, Busy or
    /// WriteFailed.
    void remove(std::string_view name);

    /// @brief Moves the file to `external-tools.unreadable-<YYYYMMDD-HHMMSS>.json` beside it.
    ///
    /// Never replaces a file; the next write starts a new one. Only a file that is unreadable
    /// when the lock is held is moved.
    /// @return The new path.
    /// @throws ExternalToolError NotFound (there is no file), NewerFile, NotUnreadable (the file
    /// reads fine), Busy or WriteFailed.
    std::filesystem::path setAside();

private:
    std::filesystem::path directory_;
};

} // namespace arraw
