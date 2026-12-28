#include "ToolProcess.h"

#include <ExternalTools.h>
#include <Progress.h>

#include <QProcess>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <system_error>
#include <utility>

#ifndef _WIN32
#include <signal.h>
#include <unistd.h>
#endif

namespace arraw {

namespace {

namespace fs = std::filesystem;

/// @brief How often the wait looks at the cancellation channel, in milliseconds.
constexpr int pollMs = 100;

/// @brief How long a terminated program has to end before it is killed, in milliseconds (ADR 063
/// §8).
constexpr int terminateGraceMs = 2000;

/// @brief Most bytes of output a result's log tail holds.
constexpr std::size_t tailBytes = 4096;

/// @brief Most lines of output a result's log tail holds.
constexpr std::size_t tailLines = 20;

/// @brief Whether this platform starts `.bat` and `.cmd` files through `cmd`.
#ifdef _WIN32
constexpr bool cmdOnThisPlatform = true;
#else
constexpr bool cmdOnThisPlatform = false;
#endif

/// @brief Makes a QString of a path.
QString qpath(const fs::path& path) {
    return QString::fromStdU16String(path.u16string());
}

/// @brief Gives a path as UTF-8 text, for a message.
std::string textOf(const fs::path& path) {
    const std::u8string utf8 = path.u8string();
    return {utf8.begin(), utf8.end()};
}

/// @brief Gives a string in ASCII lower case.
std::string lowered(std::string_view text) {
    std::string result(text);
    std::ranges::transform(result, result.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    return result;
}

/// @brief Shows a command in the log: parts that are empty or hold blanks or quotes are quoted.
std::string shownCommand(const std::vector<std::string>& argv) {
    std::string shown;
    for (const std::string& part : argv) {
        if (!shown.empty()) {
            shown += ' ';
        }
        const bool plain = !part.empty() && part.find_first_of(" \t\"'\\") == std::string::npos;
        if (plain) {
            shown += part;
            continue;
        }
        shown += '"';
        for (const char c : part) {
            if (c == '"' || c == '\\') {
                shown += '\\';
            }
            shown += c;
        }
        shown += '"';
    }
    return shown;
}

/// @brief Appends text to the log.
/// @return Whether it was written.
bool appendToLog(const fs::path& logFile, std::string_view text) {
    std::ofstream out(logFile, std::ios::binary | std::ios::app);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    out.flush();
    return static_cast<bool>(out);
}

/// @brief Gives the size of a file, 0 when it cannot be read.
std::uintmax_t sizeOf(const fs::path& file) {
    std::error_code error;
    const std::uintmax_t size = fs::file_size(file, error);
    return error ? 0 : size;
}

/// @brief Reads at most the last tailBytes of a file from an offset on.
std::string readEnd(const fs::path& file, std::uintmax_t from) {
    const std::uintmax_t size = sizeOf(file);
    if (size <= from) {
        return {};
    }
    const std::uintmax_t start = std::max(from, size - std::min<std::uintmax_t>(size, tailBytes));
    std::ifstream in(file, std::ios::binary);
    in.seekg(static_cast<std::streamoff>(start));
    std::string text(static_cast<std::size_t>(size - start), '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(std::max<std::streamsize>(in.gcount(), 0)));
    if (start > from) {
        // Cut inside the output: the first line is partial.
        const std::size_t newline = text.find('\n');
        text.erase(0, newline == std::string::npos ? 0 : newline + 1);
    }
    return text;
}

/// @brief Keeps the last tailLines lines of a text.
std::string lastLines(const std::string& text) {
    // A final newline ends the last line rather than starting another.
    std::size_t end = !text.empty() && text.back() == '\n' ? text.size() - 1 : text.size();
    for (std::size_t lines = 0; end > 0;) {
        const std::size_t newline = text.rfind('\n', end - 1);
        if (newline == std::string::npos) {
            break;
        }
        if (++lines == tailLines) {
            return text.substr(newline + 1);
        }
        end = newline;
    }
    return text;
}

/// @brief Sets the program and arguments of a process for a step.
void setCommand(QProcess& process, const std::vector<std::string>& argv) {
#ifdef _WIN32
    if (runsThroughCmd(argv.front())) {
        process.setProgram(qEnvironmentVariable("ComSpec", QStringLiteral("cmd.exe")));
        process.setNativeArguments(QString::fromUtf8(cmdArguments(argv)));
        return;
    }
#endif
    process.setProgram(QString::fromUtf8(argv.front()));
    QStringList arguments;
    for (std::size_t i = 1; i < argv.size(); ++i) {
        arguments.push_back(QString::fromUtf8(argv[i]));
    }
    process.setArguments(arguments);
}

/// @brief Ends a running program: asks it to terminate, and kills it after the grace.
///
/// On POSIX the program leads its own process group (see runToolStep), and the signals go to the
/// whole group, so that the children of a script end with it; once the program has ended or the
/// grace has run out, the group is killed, so that no child that ignores SIGTERM lives on. On
/// Windows only the program itself is ended: the children of a batch file or a script can outlive
/// a cancel (a Job object would end them; see the open items of external-tools-hook-plan.md).
void endProcess(QProcess& process) {
#ifndef _WIN32
    const auto pid = static_cast<pid_t>(process.processId());
    if (pid > 0) {
        ::kill(-pid, SIGTERM);
        process.waitForFinished(terminateGraceMs);
        ::kill(-pid, SIGKILL);
        process.waitForFinished(terminateGraceMs);
        return;
    }
#endif
    // A Windows console program ignores terminate(); kill() always ends it.
    process.terminate();
    if (!process.waitForFinished(terminateGraceMs)) {
        process.kill();
        process.waitForFinished(terminateGraceMs);
    }
}

} // namespace

bool runsThroughCmd(std::string_view program) {
    const std::size_t slash = program.find_last_of("/\\");
    const std::string name =
        lowered(slash == std::string_view::npos ? program : program.substr(slash + 1));
    const auto endsWith = [&name](std::string_view suffix) {
        return name.size() > suffix.size() && name.ends_with(suffix);
    };
    return name == "cmd" || name == "cmd.exe" || endsWith(".bat") || endsWith(".cmd");
}

std::optional<std::string> cmdStepProblem(const std::vector<std::string>& argv) {
    for (const std::string& part : argv) {
        if (auto problem = cmdArgumentProblem(part)) {
            return problem;
        }
    }
    return std::nullopt;
}

std::string cmdArguments(const std::vector<std::string>& argv) {
    // /s: cmd strips the outer quotes and runs the rest as written.
    std::string line = "/d /s /c \"";
    for (std::size_t i = 0; i < argv.size(); ++i) {
        std::string part = argv[i];
        bool quoted = part.empty() || part.find_first_of(" \t,;=") != std::string::npos;
        if (i == 0) {
            std::ranges::replace(part, '/', '\\');
            quoted = true;
        } else {
            line += ' ';
        }
        line += quoted ? '"' + part + '"' : part;
    }
    line += '"';
    return line;
}

ToolStepResult runToolStep(const std::vector<std::string>& argv, const fs::path& workdir,
                           const fs::path& logFile, const ProgressChannel* cancel) {
    ToolStepResult result;
    const std::string program = argv.empty() ? std::string() : argv.front();
    const std::string named = '"' + program + '"';
    if (!appendToLog(logFile, "== Running: " + shownCommand(argv) + "\n")) {
        result.notStarted = true;
        result.error =
            named + " was not started: the log \"" + textOf(logFile) + "\" cannot be written.";
        return result;
    }
    const auto notStarted = [&](std::string error) {
        result.notStarted = true;
        result.error = std::move(error);
        appendToLog(logFile, "== Not started: " + result.error + "\n\n");
        return result;
    };
    if (program.empty()) {
        return notStarted("The step has no program.");
    }
    if (cmdOnThisPlatform && runsThroughCmd(program)) {
        if (const auto problem = cmdStepProblem(argv)) {
            return notStarted(named + " was not started: " + *problem);
        }
    }
    if (cancel != nullptr && cancel->cancelled()) {
        result.cancelled = true;
        result.error = named + " was cancelled before it started.";
        appendToLog(logFile, "== Cancelled before it started\n\n");
        return result;
    }

    QProcess process;
    setCommand(process, argv);
    process.setWorkingDirectory(qpath(workdir));
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.setStandardInputFile(QProcess::nullDevice());
    process.setStandardOutputFile(qpath(logFile), QIODevice::Append);
#ifndef _WIN32
    // Its own process group, so that a cancel reaches the program's children too.
    process.setChildProcessModifier([] { ::setpgid(0, 0); });
#endif
    const std::uintmax_t outputStart = sizeOf(logFile);
    process.start();
    if (!process.waitForStarted(-1)) {
        return notStarted(
            named + " could not be started: " + process.errorString().toUtf8().toStdString() + ".");
    }

    while (!process.waitForFinished(pollMs)) {
        if (process.state() == QProcess::NotRunning) {
            break;
        }
        if (cancel != nullptr && cancel->cancelled()) {
            result.cancelled = true;
            endProcess(process);
            break;
        }
    }

    const std::string output = readEnd(logFile, outputStart);
    result.logTail = lastLines(output);
    std::string footer = !output.empty() && output.back() != '\n' ? "\n" : "";
    if (result.cancelled) {
        result.error = named + " was cancelled.";
        footer += "== Cancelled";
    } else if (process.exitStatus() == QProcess::CrashExit) {
        result.crashed = true;
        result.error = named + " crashed.";
        footer += "== Crashed";
    } else {
        result.exitCode = process.exitCode();
        footer += "== Exited with code " + std::to_string(result.exitCode);
        if (result.exitCode != 0) {
            result.error = named + " exited with code " + std::to_string(result.exitCode) + ".";
        }
    }
    appendToLog(logFile, footer + "\n\n");
    return result;
}

} // namespace arraw
