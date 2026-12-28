#pragma once

#include <functional>
#include <iosfwd>
#include <string>
#include <vector>

/// @brief The `arraw-cli` command line, separated from its `main`.
///
/// `main` does nothing but collect `argv`, call ::arraw::cli::run, and construct
/// the Qt application a command asks for. Everything else lives here so the tests can drive
/// the command line in-process and assert on what it writes to each stream;
/// see ADR 006.
namespace arraw::cli {

/// @brief Process exit codes, which scripts depend on.
///
/// Usage errors are distinguished from export failures because a script that
/// retries on failure would otherwise loop forever on a mistyped flag.
enum ExitCode {
    Success = 0,    ///< Every input was exported, or the probe passed.
    Failed = 1,     ///< At least one input could not be exported, or the probe failed.
    UsageError = 2, ///< The command line itself was wrong.
};

/// @brief Kind of Qt application a command runs inside.
enum class ApplicationKind {
    Core,            ///< Qt Core only: image codecs, and no platform plugin or graphics driver.
    Gui,             ///< A platform plugin too, which graphics devices are created through; the
                     ///< one `QT_QPA_PLATFORM` names, if any.
    OffscreenDevice, ///< As Gui, for a device that needs no display: on arraw's headless
                     ///< platform where there is one, whatever `QT_QPA_PLATFORM` says.
};

/// @brief Starts the Qt application a command needs.
///
/// A command calls it once its arguments are known to be good and before it
/// does any work, so help and usage errors never load a platform plugin: one
/// that cannot start aborts the process, and Qt offers no way to catch that.
/// `main` constructs the application, and the first request wins; the tests,
/// already inside one, only record what was asked.
using StartApplication = std::function<void(ApplicationKind)>;

/// @brief Runs one invocation of the command line.
///
/// @param arguments Arguments *without* the program name.
/// @param out Text the caller asked for: help and version when requested
/// outright, a probe's report, and machine-readable output later. An export
/// writes nothing here, which is what keeps that channel free.
/// @param err Everything else: progress, warnings, errors, and the usage text
/// printed *at* someone who got the command line wrong.
/// @param start Starts the Qt application, when a command gets as far as needing one.
/// @return One of ::ExitCode.
[[nodiscard]] int run(const std::vector<std::string>& arguments, std::ostream& out,
                      std::ostream& err, const StartApplication& start);

} // namespace arraw::cli
