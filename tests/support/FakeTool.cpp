/// @file
/// @brief `arraw-fake-tool`: a stand-in for an external tool, for the tests of tool runs.
///
/// Compiled rather than scripted, so that the tests run the same on every platform. Commands:
/// - `copy SRC DST`: copies a file;
/// - `merge OUT IN…`: copies the first input to OUT, as a merge whose result is a frame;
/// - `fail CODE [COUNT]`: writes COUNT numbered lines to stdout and one to stderr, exits CODE;
/// - `sleep SECONDS [ignore-terminate]`: waits, optionally deaf to a polite termination;
/// - `crash`: aborts, as a program that crashes;
/// - `args OUT ARG…`: writes each ARG on a line of OUT, echoes them to stdout and their count
///   to stderr.
/// Relative paths are relative to the current directory. Arguments are UTF-8, also on Windows.

#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;

/// @brief Makes a path of UTF-8 text.
fs::path pathOf(const std::string& text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}

/// @brief Copies a file over any file of that name.
/// @return 0, or 1 with a message on stderr.
int copyFile(const std::string& from, const std::string& to) {
    std::error_code error;
    fs::copy_file(pathOf(from), pathOf(to), fs::copy_options::overwrite_existing, error);
    if (error) {
        std::cerr << "arraw-fake-tool: cannot copy " << from << " to " << to << ": "
                  << error.message() << '\n';
        return 1;
    }
    return 0;
}

/// @brief Prints how the tool is used and gives the exit code of a usage error.
int usage() {
    std::cerr << "usage: arraw-fake-tool copy SRC DST | merge OUT IN... | fail CODE [COUNT] |"
                 " sleep SECONDS [ignore-terminate] | crash | args OUT ARG...\n";
    return 64;
}

/// @brief Runs a command.
/// @param args Command and its arguments, UTF-8.
int run(const std::vector<std::string>& args) {
    if (args.empty()) {
        return usage();
    }
    const std::string& command = args[0];
    if (command == "copy" && args.size() == 3) {
        const int code = copyFile(args[1], args[2]);
        if (code == 0) {
            std::cout << "copied " << args[1] << " to " << args[2] << '\n';
        }
        return code;
    }
    if (command == "merge" && args.size() >= 3) {
        const int code = copyFile(args[2], args[1]);
        if (code == 0) {
            std::cout << "merged " << args.size() - 2 << " frames into " << args[1] << '\n';
        }
        return code;
    }
    if (command == "fail" && (args.size() == 2 || args.size() == 3)) {
        const int count = args.size() == 3 ? std::atoi(args[2].c_str()) : 0;
        for (int line = 1; line <= count; ++line) {
            std::cout << "line " << line << '\n';
        }
        std::cout.flush();
        std::cerr << "failing with code " << args[1] << '\n';
        return std::atoi(args[1].c_str());
    }
    if (command == "sleep" && (args.size() == 2 || args.size() == 3)) {
        if (args.size() == 3) {
            if (args[2] != "ignore-terminate") {
                return usage();
            }
            std::signal(SIGTERM, SIG_IGN);
        }
        std::cout << "sleeping" << std::endl;
        std::this_thread::sleep_for(std::chrono::seconds(std::atoi(args[1].c_str())));
        return 0;
    }
    if (command == "crash" && args.size() == 1) {
        std::cout << "crashing" << std::endl;
#ifdef _MSC_VER
        // No message box or error report that would hold the test up.
        _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
        std::abort();
    }
    if (command == "args" && args.size() >= 2) {
        std::ofstream out(pathOf(args[1]), std::ios::binary);
        for (std::size_t i = 2; i < args.size(); ++i) {
            out << args[i] << '\n';
            std::cout << args[i] << '\n';
        }
        std::cout.flush();
        std::cerr << args.size() - 2 << " arguments\n";
        return out ? 0 : 1;
    }
    return usage();
}

} // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[]) {
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        const std::u8string utf8 = fs::path(argv[i]).u8string();
        args.emplace_back(utf8.begin(), utf8.end());
    }
    return run(args);
}
#else
int main(int argc, char* argv[]) {
    return run(std::vector<std::string>(argv + 1, argv + argc));
}
#endif
