#include "ToolCommand.h"

#include "Command.h"
#include "DeviceChoice.h"
#include "ExportPresetCommand.h"
#include "ExternalToolsJson.h"
#include "GpuRenderDevice.h"
#include "PathKeys.h"
#include "ShotInputs.h"
#include "StreamDiagnostics.h"
#include "TerminalStyle.h"

#include <Diagnostics.h>
#include <ExportPresets.h>
#include <ExternalToolRun.h>
#include <ExternalTools.h>
#include <Progress.h>
#include <RenderDevice.h>

#include <QCommandLineParser>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <optional>
#include <ostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace arraw;

namespace {

/// @brief Reports a usage problem of `tool`.
int usageError(std::ostream& err, const std::string& message) {
    return cli::commandUsageError(err, "tool", message);
}

/// @brief Declares the options and help of `tool`.
void configure(QCommandLineParser& parser) {
    parser.setApplicationDescription(
        "List, show and run external tools, such as the panorama and focus stack ones.\n"
        "\n"
        "A tool runs programs on frames made from the inputs and imports what they write as\n"
        "a photograph beside the first input, under a free name, with a sidecar that says\n"
        "where it came from. `list` prints one tool per line, the built-in ones marked, with\n"
        "the frame modes it accepts (the default marked *); tools whose programs are not\n"
        "found are reported on stderr. `show NAME` prints the tool as an entry of the tools\n"
        "file. `run NAME FILE...` prints the path of the result. The tools file lives in the\n"
        "directory of --config-dir, else of ARRAW_CONFIG_DIR, else the user's arraw\n"
        "configuration directory. Frame modes: original (the files as they are),\n"
        "ignore-settings (rendered from the default state), apply-settings (rendered with\n"
        "each shot's own settings) and linear (camera-space frames; the result is a linear DNG).\n"
        "The exit status is 0 on success, 1 when the run failed, which includes a failed\n"
        "check of the frames, and 2 for a usage error, which includes a tool that does not\n"
        "exist or whose programs are missing.");
    parser.addHelpOption();
    cli::addConfigDirOption(parser);
    cli::addLogFormatOption(parser);
    cli::addDeviceOptions(parser);
    parser.addOption({"mode",
                      "Frame mode of `run`: original, ignore-settings, apply-settings or linear, "
                      "as far as the tool accepts it. Default: the tool's.",
                      "mode"});
    parser.addOption({"reference",
                      "Input of `run` whose exposure, white balance and lens the result follows. "
                      "Default: the first input.",
                      "file"});
    parser.addOption({"keep-workdir", "Keep the working folder of `run` after a success too."});
    parser.addPositionalArgument("action", "list, show or run.", "tool list|show|run");
    parser.addPositionalArgument("name", "Name of the tool.", "[name]");
    parser.addPositionalArgument("files", "Files or folders to run the tool on.", "[file...]");
}

/// @brief Opens the tools of `--config-dir`, or of the standard configuration directory.
std::optional<ExternalToolStore> openTools(const QCommandLineParser& parser, std::ostream& err,
                                           int& code) {
    try {
        if (parser.isSet("config-dir")) {
            return ExternalToolStore(
                std::filesystem::path(parser.value("config-dir").toStdU16String()));
        }
        return ExternalToolStore::standard();
    } catch (const std::exception& problem) {
        code = usageError(err, problem.what());
        return std::nullopt;
    }
}

/// @brief Gives the programs of a tool that are not found.
std::vector<std::string> missingPrograms(const std::vector<ProgramLocation>& programs) {
    std::vector<std::string> missing;
    for (const ProgramLocation& program : programs) {
        if (!program.found()) {
            missing.push_back(program.program);
        }
    }
    return missing;
}

/// @brief Joins words with `, `.
std::string joined(const std::vector<std::string>& words) {
    std::string text;
    for (const std::string& word : words) {
        text += (text.empty() ? "" : ", ") + word;
    }
    return text;
}

/// @brief Gives the token of a phase of a run.
std::string_view tokenOf(ToolPhase phase) {
    switch (phase) {
    case ToolPhase::HandingOver:
        return "handing-over";
    case ToolPhase::Running:
        return "running";
    case ToolPhase::Importing:
        return "importing";
    }
    return "unknown";
}

/// @brief Gives the token of the reason a frame cannot go.
std::string_view tokenOf(FrameProblemReason reason) {
    switch (reason) {
    case FrameProblemReason::SidecarUnreadable:
        return "sidecar-unreadable";
    case FrameProblemReason::NotRaw:
        return "not-raw";
    case FrameProblemReason::DifferentCamera:
        return "different-camera";
    case FrameProblemReason::MissingCapture:
        return "missing-capture";
    case FrameProblemReason::ExposureSpread:
        return "exposure-spread";
    case FrameProblemReason::SizeMismatch:
        return "size-mismatch";
    }
    return "unknown";
}

/// @brief Reports that a tool's programs are not found.
void reportMissing(DiagnosticLog& log, const ExternalTool& tool,
                   const std::vector<std::string>& missing) {
    log.record({.notice = Notice::ExternalToolProgramsMissing,
                .severity = Severity::Warning,
                .values = {tool.name, joined(missing)}});
}

/// @brief Writes the tools, and reports what is missing and what cannot be used.
int list(const ExternalToolStore& store, cli::LogFormat format, std::ostream& out,
         std::ostream& err) {
    cli::StreamDiagnostics log(err, format);
    const ExternalToolCatalog catalog = store.read(log);
    for (const ExternalTool& tool : catalog.tools) {
        out << tool.name;
        if (tool.builtIn) {
            out << " (built-in)";
        } else if (tool.shadowed) {
            out << " (hidden by the built-in tool of the same name)";
        }
        out << "  modes:";
        for (const FrameMode mode : tool.modes) {
            out << " " << tokenOf(mode) << (mode == tool.defaultMode ? "*" : "");
        }
        out << "\n";
        const std::vector<std::string> missing =
            missingPrograms(findPrograms(tool, catalog.searchPaths));
        if (!missing.empty()) {
            reportMissing(log, tool, missing);
        }
    }
    return cli::Success;
}

/// @brief Finds a tool by name, reporting why when it cannot be used.
/// @param catalog Receives what the file holds.
/// @return The tool, which lives in @p catalog, or nothing after reporting the problem.
const ExternalTool* findTool(const ExternalToolStore& store, std::string_view name,
                             ExternalToolCatalog& catalog, DiagnosticLog& log, std::ostream& err,
                             int& code) {
    const std::string file = store.file().string();
    const std::string hint = "\n       `arraw-cli tool list` shows the tools";
    catalog = store.read(log);
    // Built-in tools come first, so a tool of the file that shadows one is not the one found.
    for (const ExternalTool& tool : catalog.tools) {
        if (presetNamesEqual(tool.name, name)) {
            return &tool;
        }
    }
    if (catalog.state == ExportPresetFileState::Unreadable) {
        code = usageError(err, "the tools file " + file + " cannot be read (" + catalog.problem +
                                   "), so '" + std::string(name) + "' is not found" + hint);
        return nullptr;
    }
    for (const UnusableExternalTool& tool : catalog.unusable) {
        if (presetNamesEqual(tool.name, name)) {
            code = usageError(err, "the tool '" + tool.name + "' in " + file +
                                       " cannot be used by this arraw: " + tool.reason + hint);
            return nullptr;
        }
    }
    code = usageError(err, "no tool is named '" + std::string(name) + "'" +
                               (catalog.state == ExportPresetFileState::Missing
                                    ? " (there is no tools file, " + file + ")"
                                    : " in " + file) +
                               hint);
    return nullptr;
}

/// @brief What `tool run` was asked for, once the arguments are good.
struct RunRequest {
    ExternalToolJob job;
    cli::LogFormat format = cli::LogFormat::Text;
    cli::DeviceOptions devices;
};

/// @brief Reads and checks the arguments of `run` that do not need the frames' contents.
/// @return The request, or nothing after reporting the problem.
std::optional<RunRequest> buildRun(const QCommandLineParser& parser,
                                   const ExternalToolCatalog& catalog, const ExternalTool& tool,
                                   cli::LogFormat format,
                                   const std::vector<std::filesystem::path>& inputs,
                                   std::ostream& err, int& code) {
    RunRequest request;
    request.format = format;
    request.job.tool = tool;
    const auto devices = cli::parseDeviceOptions(parser, "tool", err, code);
    if (!devices) {
        return std::nullopt;
    }
    request.devices = *devices;
    request.job.devicePolicy = cli::policyOf(*devices);
    request.job.deviceFactory = gpuDeviceFactory(devices->backend, devices->device.adapter);

    if (parser.isSet("mode")) {
        const std::string token = parser.value("mode").toStdString();
        const auto mode = parseFrameMode(token);
        if (!mode) {
            code = usageError(err, "unknown --mode '" + token +
                                       "'; expected original, ignore-settings, apply-settings "
                                       "or linear");
            return std::nullopt;
        }
        if (std::ranges::find(tool.modes, *mode) == tool.modes.end()) {
            std::vector<std::string> accepted;
            for (const FrameMode each : tool.modes) {
                accepted.emplace_back(tokenOf(each));
            }
            code = usageError(err, "the tool " + tool.name + " does not accept the mode " + token +
                                       "; it accepts " + joined(accepted));
            return std::nullopt;
        }
        request.job.mode = *mode;
    }

    const auto minimum = static_cast<std::size_t>(minimumFrames(tool.kind));
    if (inputs.size() < minimum) {
        code = usageError(err, "the tool " + tool.name + " needs at least " +
                                   std::to_string(minimum) + " input" + (minimum == 1 ? "" : "s") +
                                   ", " + std::to_string(inputs.size()) + " given");
        return std::nullopt;
    }
    FilesByKey seen;
    for (const std::filesystem::path& input : inputs) {
        if (sameFileIn(input, seen)) {
            code = usageError(err, "the input " + input.string() + " is given twice");
            return std::nullopt;
        }
        seen.emplace(pathKey(input), input);
    }
    request.job.frames = inputs;
    if (parser.isSet("reference")) {
        const std::filesystem::path reference(parser.value("reference").toStdU16String());
        const auto same = sameFileIn(reference, seen);
        const auto found = same ? std::ranges::find(inputs, *same) : inputs.end();
        if (found == inputs.end()) {
            code =
                usageError(err, "--reference " + reference.string() + " is not one of the inputs");
            return std::nullopt;
        }
        request.job.reference = static_cast<std::size_t>(found - inputs.begin());
    }

    request.job.programs = findPrograms(tool, catalog.searchPaths);
    if (const auto missing = missingPrograms(request.job.programs); !missing.empty()) {
        code = usageError(err, "the tool " + tool.name +
                                   " needs programs that are not found: " + joined(missing));
        return std::nullopt;
    }
    if (catalog.workRoot) {
        request.job.workRoot = *catalog.workRoot;
    }
    request.job.keepWorkdir = parser.isSet("keep-workdir");
    return request;
}

/// @brief The channel an interrupt (Ctrl+C) cancels, or null when no run is listening.
std::atomic<ProgressChannel*> interruptTarget{nullptr};

static_assert(std::atomic<ProgressChannel*>::is_always_lock_free);
static_assert(std::atomic<bool>::is_always_lock_free);

/// @brief Cancels the listening channel directly; its flag is a lock-free atomic store.
extern "C" void onInterrupt(int) {
    if (auto* channel = interruptTarget.load()) {
        channel->cancel();
    }
}

/// @brief Turns an interrupt into a cancellation of a channel, for as long as it lives.
///
/// Each step of a run leads its own process group, so the terminal's SIGINT no longer reaches the
/// tool; the run is asked to stop, and it stops the tool. The handler cancels the channel
/// directly; nothing polls.
class InterruptCancel {
public:
    explicit InterruptCancel(ProgressChannel& channel) {
        interruptTarget.store(&channel);
        previous_ = std::signal(SIGINT, onInterrupt);
    }

    InterruptCancel(const InterruptCancel&) = delete;
    InterruptCancel& operator=(const InterruptCancel&) = delete;

    ~InterruptCancel() {
        if (previous_ != SIG_ERR) {
            std::signal(SIGINT, previous_);
        }
        interruptTarget.store(nullptr);
    }

private:
    void (*previous_)(int) = SIG_DFL;
};

/// @brief Runs the tool, reports how it went and prints the result.
int runTool(const RunRequest& request, std::ostream& out, std::ostream& err) {
    cli::StreamDiagnostics log(err, request.format);
    std::string last;
    const auto onProgress = [&](const ToolProgress& progress) {
        // One line per frame or step of the run, not one per fraction.
        const std::size_t position =
            progress.phase == ToolPhase::Importing ? 0 : progress.index + 1;
        const std::string key =
            std::to_string(static_cast<int>(progress.phase)) + ":" + std::to_string(position);
        if (key != last) {
            last = key;
            log.record(
                {.notice = Notice::ExternalToolProgress,
                 .severity = Severity::Info,
                 .values = {std::string(tokenOf(progress.phase)), static_cast<double>(position),
                            static_cast<double>(progress.count), progress.label}});
        }
    };
    ProgressChannel cancel;
    ExternalToolResult result;
    try {
        const InterruptCancel interrupt(cancel);
        result = runExternalTool(request.job, onProgress, log, &cancel);
    } catch (const std::invalid_argument& problem) {
        // What the checks before the run did not see: a usage problem all the same.
        return cli::commandUsageError(err, "tool", problem.what());
    } catch (const std::exception& problem) {
        log.record({.notice = Notice::ExternalToolFailed,
                    .severity = Severity::Error,
                    .values = {std::string(), std::string(problem.what())}});
        return cli::Failed;
    }
    for (const std::string& warning : result.warnings) {
        log.record({.notice = Notice::ExternalToolWarning,
                    .severity = Severity::Warning,
                    .values = {warning}});
    }
    if (!result.succeeded()) {
        for (const FrameProblem& problem : result.problems) {
            log.record({.notice = Notice::ExternalToolFrameRejected,
                        .severity = Severity::Error,
                        .subject = problem.frame < request.job.frames.size()
                                       ? std::optional(request.job.frames[problem.frame])
                                       : std::nullopt,
                        .values = {std::string(tokenOf(problem.reason)), problem.detail}});
        }
        if (result.problems.empty()) {
            Diagnostic failed{
                .notice = Notice::ExternalToolFailed,
                .severity = Severity::Error,
                .values = {result.failedStep ? std::to_string(*result.failedStep + 1)
                                             : std::string(),
                           result.cancelled ? std::string("cancelled") : result.error}};
            if (!result.log.empty()) {
                failed.subject = result.log;
            }
            log.record(failed);
        }
    }
    if (!result.workdir.empty()) {
        log.record({.notice = Notice::ExternalToolWorkdirKept,
                    .severity = Severity::Info,
                    .subject = result.workdir});
    }
    if (!result.succeeded()) {
        return cli::Failed;
    }
    out << result.result.string() << "\n";
    return cli::Success;
}

} // namespace

int cli::runToolCommand(const QStringList& arguments, std::ostream& out, std::ostream& err,
                        const StartApplication& start) {
    QCommandLineParser parser;
    configure(parser);
    if (!parser.parse(arguments)) {
        return usageError(err, parser.errorText().toStdString());
    }
    if (parser.isSet("help")) {
        writeStyledHelp(out, commandHelp(parser));
        return Success;
    }
    const QStringList positionals = parser.positionalArguments();
    if (positionals.isEmpty()) {
        return usageError(err, "give an action: list, show NAME or run NAME FILE...");
    }
    const std::string action = positionals.front().toStdString();
    if (action != "list" && action != "show" && action != "run") {
        return usageError(err, "unknown action '" + action +
                                   "'; expected list, show NAME or run NAME FILE...");
    }
    if (action == "list" && positionals.size() != 1) {
        return usageError(err, "list takes no arguments");
    }
    if (action == "show" && positionals.size() != 2) {
        return usageError(err, "show takes one tool name");
    }
    if (action == "run" && positionals.size() < 2) {
        return usageError(err, "run takes a tool name and the files to run it on");
    }
    for (const char* option : {"mode", "reference", "keep-workdir"}) {
        if (action != "run" && parser.isSet(option)) {
            return usageError(err, std::string("--") + option + " is an option of run");
        }
    }
    int code = Success;
    const auto format = readLogFormat(parser, "tool", err, code);
    if (!format) {
        return code;
    }
    const auto store = openTools(parser, err, code);
    if (!store) {
        return code;
    }
    if (action == "list") {
        start(ApplicationKind::Core);
        return list(*store, *format, out, err);
    }

    StreamDiagnostics log(err, *format);
    ExternalToolCatalog catalog;
    const ExternalTool* found =
        findTool(*store, positionals[1].toStdString(), catalog, log, err, code);
    if (found == nullptr) {
        return code;
    }
    if (action == "show") {
        start(ApplicationKind::Core);
        out << externalToolToJson(*found);
        return Success;
    }

    std::vector<std::filesystem::path> files;
    for (qsizetype i = 2; i < positionals.size(); ++i) {
        files.emplace_back(positionals[i].toStdU16String());
    }
    const ExpandedInputs expanded = expandInputs(files, log);
    if (expanded.unreadableFolders > 0) {
        return Failed;
    }
    std::vector<std::filesystem::path> inputs;
    for (const ShotInput& photograph : expanded.photographs) {
        inputs.push_back(photograph.path);
    }
    const auto request = buildRun(parser, catalog, *found, *format, inputs, err, code);
    if (!request) {
        return code;
    }
    // Rendering is the only thing that looks for a device: handing the files over as they are
    // needs Qt Core for the image codecs, and no graphics stack.
    const FrameMode mode = request->job.mode.value_or(found->defaultMode);
    start(mode == FrameMode::Original
              ? ApplicationKind::Core
              : applicationKindFor(request->devices, currentDeviceEnvironment()));
    return runTool(*request, out, err);
}
