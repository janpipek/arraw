#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace arraw {

class ProgressChannel;

/// @brief How one program run of an external tool ended.
struct ToolStepResult {
    /// @brief Exit code of a program that ended by itself; 0 otherwise.
    int exitCode = 0;

    /// @brief Whether the program crashed, or was killed by something other than a cancellation.
    ///
    /// On Windows a crash usually comes back as a normal exit with an NTSTATUS code, such as
    /// 0xC0000005, so it is reported as that exit code rather than as a crash.
    bool crashed = false;

    /// @brief Whether the run was cancelled, before or while the program ran.
    bool cancelled = false;

    /// @brief Whether the program was never started: not found, refused or not startable.
    bool notStarted = false;

    /// @brief Sentence naming the program and what went wrong; empty after a success.
    std::string error;

    /// @brief Last lines the program wrote, stdout and stderr merged; at most a few kilobytes.
    std::string logTail;

    /// @brief Whether the program ran and exited with code 0.
    [[nodiscard]] bool succeeded() const {
        return !notStarted && !cancelled && !crashed && exitCode == 0;
    }
};

/// @brief Runs one step of an external tool and waits for it to end.
///
/// The program is started directly, without a shell, with its arguments as given (UTF-8), in
/// @p workdir, with the environment of this process and no standard input. Its stdout and stderr
/// are appended to @p logFile, after a header line that shows the command and before a footer
/// line that says how it ended. On Windows, a `cmd.exe`, `.bat` or `.cmd` program runs as
/// `cmd /d /s /c …`, and only once ::arraw::cmdStepProblem finds nothing wrong with the step.
///
/// The wait has no timeout. Cancelling @p cancel, from any thread, terminates the program, and
/// kills it when it is still running two seconds later; the call returns once the program has
/// ended or the wait after the kill has run out. On POSIX the program leads its own process group
/// and the whole group is ended, so a script's children end with it. On Windows only the program
/// itself is ended, so the children of a batch file or a script can outlive a cancel.
/// @param argv Program, as a path or a name looked up in `PATH`, followed by its arguments.
/// @param workdir Current directory of the program; it must exist.
/// @param logFile File the header, the program's output and the footer are appended to.
/// @param cancel Channel to cancel the step by, or null for none; its progress is not reported.
/// @return How the step ended. Nothing is thrown.
[[nodiscard]] ToolStepResult runToolStep(const std::vector<std::string>& argv,
                                         const std::filesystem::path& workdir,
                                         const std::filesystem::path& logFile,
                                         const ProgressChannel* cancel);

/// @brief Tells whether Windows starts a program through `cmd`.
///
/// Answers the same on every platform, so that the rule can be tested anywhere.
/// @param program Program of a step, as a path or a name.
/// @return True for `cmd` or `cmd.exe`, and for a `.bat` or `.cmd` file, in any case.
[[nodiscard]] bool runsThroughCmd(std::string_view program);

/// @brief Reports the first part of a step that `cmd` would interpret.
/// @param argv Program and expanded arguments of a step that runs through `cmd`.
/// @return A sentence naming the argument (see ::arraw::cmdArgumentProblem); nothing when every
///         part is safe.
[[nodiscard]] std::optional<std::string> cmdStepProblem(const std::vector<std::string>& argv);

/// @brief Builds the arguments of `cmd` that run a step: `/d /s /c "PROGRAM ARGS…"`.
///
/// The program, and every argument that is empty or holds a separator `cmd` splits on, is
/// quoted. The step must have passed ::arraw::cmdStepProblem, so that no part holds a quote.
/// @param argv Program and expanded arguments.
/// @return Command line to give `cmd` after its own name.
[[nodiscard]] std::string cmdArguments(const std::vector<std::string>& argv);

} // namespace arraw
