#include "ToolProcess.h"
#include "support/TempDir.h"

#include <Progress.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <signal.h>
#include <unistd.h>

#include <cerrno>
#endif

#ifndef ARRAW_FAKE_TOOL
#error "ARRAW_FAKE_TOOL must name the arraw-fake-tool executable; see tests/CMakeLists.txt"
#endif

using namespace arraw;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::EndsWith;
using Strings = std::vector<std::string>;

namespace {

namespace fs = std::filesystem;

/// @brief Makes a step of the fake tool.
Strings fakeStep(const Strings& args) {
    Strings argv{ARRAW_FAKE_TOOL};
    argv.insert(argv.end(), args.begin(), args.end());
    return argv;
}

/// @brief Makes a path of UTF-8 text.
fs::path pathOf(const std::string& text) {
    return fs::path(std::u8string(text.begin(), text.end()));
}

/// @brief Gives a path as UTF-8 text.
std::string textOf(const fs::path& path) {
    const std::u8string utf8 = path.u8string();
    return {utf8.begin(), utf8.end()};
}

/// @brief Reads a whole file as bytes.
std::string contentsOf(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// @brief Splits a text into its lines, without their line ends.
Strings linesOf(const std::string& text) {
    Strings lines;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(line);
    }
    return lines;
}

/// @brief Counts how often a text occurs in another.
std::size_t occurrences(const std::string& text, const std::string& part) {
    std::size_t count = 0;
    for (std::size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) {
        ++count;
    }
    return count;
}

} // namespace

TEST_CASE("Arguments reach the program exactly, spaces and non-ASCII included",
          "[tools][process]") {
    const test::TempDir dir;
    const Strings arguments{"two words", "Grüße aus 東京", "",
                            "*.tif",     "$HOME",          "'single'",
                            "a\"quote",  "C:\\trailing\\", "--opt=value with space"};
    Strings args{"args", "seen.txt"};
    args.insert(args.end(), arguments.begin(), arguments.end());

    const ToolStepResult result =
        runToolStep(fakeStep(args), dir.path(), dir.file("tool.log"), nullptr);

    REQUIRE(result.succeeded());
    CHECK(result.error.empty());
    CHECK(linesOf(contentsOf(dir.file("seen.txt"))) == arguments);
}

TEST_CASE("The step runs in the working folder", "[tools][process]") {
    const test::TempDir dir;
    const fs::path workdir = dir.path() / pathOf("wörk folder");
    fs::create_directory(workdir);
    const fs::path log = dir.file("tool.log");

    const ToolStepResult result =
        runToolStep(fakeStep({"args", "seen.txt", "x"}), workdir, log, nullptr);

    REQUIRE(result.succeeded());
    CHECK(fs::exists(workdir / "seen.txt"));
    CHECK_FALSE(fs::exists(dir.file("seen.txt")));
}

TEST_CASE("stdout and stderr go to the log, a header per step", "[tools][process]") {
    const test::TempDir dir;
    const fs::path log = dir.file("tool.log");
    std::ofstream(dir.file("frame-001.tif")) << "frame";

    REQUIRE(runToolStep(fakeStep({"args", "seen.txt", "alpha beta"}), dir.path(), log, nullptr)
                .succeeded());
    REQUIRE(runToolStep(fakeStep({"copy", "frame-001.tif", "result.tif"}), dir.path(), log, nullptr)
                .succeeded());

    const std::string text = contentsOf(log);
    CHECK(occurrences(text, "== Running: ") == 2);
    CHECK(occurrences(text, "== Exited with code 0") == 2);
    const std::size_t firstHeader = text.find("== Running: ");
    const std::size_t secondHeader = text.find("== Running: ", firstHeader + 1);
    // Each header shows the program, quoted if need be, then the arguments as given.
    const auto headerAt = [&text](std::size_t at) {
        return text.substr(at, text.find('\n', at) - at);
    };
    CHECK_THAT(headerAt(firstHeader), EndsWith(" args seen.txt \"alpha beta\""));
    CHECK_THAT(headerAt(secondHeader), EndsWith(" copy frame-001.tif result.tif"));

    // The first step's stdout and stderr sit between the two headers, the second's after.
    const std::size_t stdoutLine = text.find("alpha beta", text.find('\n', firstHeader));
    const std::size_t stderrLine = text.find("1 arguments");
    const std::size_t copied = text.find("copied frame-001.tif to result.tif");
    CHECK(stdoutLine < stderrLine);
    CHECK(stderrLine < secondHeader);
    CHECK(copied > secondHeader);
    CHECK(copied != std::string::npos);
    CHECK(contentsOf(dir.file("result.tif")) == "frame");
}

TEST_CASE("A non-zero exit is reported with the end of the log", "[tools][process]") {
    const test::TempDir dir;
    const fs::path log = dir.file("tool.log");

    const ToolStepResult result =
        runToolStep(fakeStep({"fail", "3", "50"}), dir.path(), log, nullptr);

    CHECK_FALSE(result.succeeded());
    CHECK(result.exitCode == 3);
    CHECK_FALSE(result.crashed);
    CHECK_FALSE(result.notStarted);
    CHECK_FALSE(result.cancelled);
    CHECK_THAT(result.error, ContainsSubstring("arraw-fake-tool") && ContainsSubstring("code 3"));

    // The tail holds the last lines of the program's own output, not the log's headers.
    const Strings tail = linesOf(result.logTail);
    REQUIRE(tail.size() == 20);
    CHECK(tail.front() == "line 32");
    CHECK(tail.back() == "failing with code 3");
    CHECK_THAT(result.logTail, !ContainsSubstring("== "));
    const Strings logLines = linesOf(contentsOf(log));
    CHECK(std::ranges::find(logLines, "line 1") != logLines.end());
    CHECK(std::ranges::find(logLines, "== Exited with code 3") != logLines.end());
}

TEST_CASE("A crash is reported as a crash, naming the program", "[tools][process]") {
    const test::TempDir dir;
    const fs::path log = dir.file("tool.log");

    const ToolStepResult result = runToolStep(fakeStep({"crash"}), dir.path(), log, nullptr);

    CHECK_FALSE(result.succeeded());
    CHECK_FALSE(result.cancelled);
    CHECK_FALSE(result.notStarted);
#ifdef _WIN32
    // A crash on Windows comes back as an exit with an NTSTATUS code, or abort()'s code 3.
    CHECK((result.crashed || result.exitCode != 0));
    CHECK_THAT(result.error, ContainsSubstring("arraw-fake-tool"));
#else
    CHECK(result.crashed);
    CHECK_THAT(result.error, ContainsSubstring("arraw-fake-tool") && ContainsSubstring("crashed"));
    CHECK_THAT(contentsOf(log), ContainsSubstring("crashing\n== Crashed\n"));
#endif
}

TEST_CASE("A program that cannot be started is named", "[tools][process]") {
    const test::TempDir dir;
    const fs::path log = dir.file("tool.log");

    SECTION("A program that does not exist") {
        const std::string missing = textOf(dir.path() / "arraw-no-such-program");
        const ToolStepResult result = runToolStep({missing, "x"}, dir.path(), log, nullptr);

        CHECK(result.notStarted);
        CHECK_FALSE(result.succeeded());
        CHECK_THAT(result.error, ContainsSubstring("\"" + missing + "\" could not be started"));
        CHECK_THAT(contentsOf(log), ContainsSubstring("== Not started: "));
    }

    SECTION("A program name not on PATH") {
        const ToolStepResult result =
            runToolStep({"arraw-no-such-program-on-path"}, dir.path(), log, nullptr);

        CHECK(result.notStarted);
        CHECK_THAT(result.error, ContainsSubstring("\"arraw-no-such-program-on-path\""));
    }

    SECTION("A working folder that does not exist") {
        const ToolStepResult result =
            runToolStep(fakeStep({"args", "seen.txt"}), dir.path() / "missing", log, nullptr);

        CHECK(result.notStarted);
        CHECK_THAT(result.error, ContainsSubstring("arraw-fake-tool"));
    }

    SECTION("A step without a program") {
        const ToolStepResult result = runToolStep({}, dir.path(), log, nullptr);

        CHECK(result.notStarted);
        CHECK(result.error == "The step has no program.");
    }

    SECTION("A log that cannot be written") {
        const ToolStepResult result = runToolStep(fakeStep({"args", "seen.txt"}), dir.path(),
                                                  dir.path() / "missing" / "tool.log", nullptr);

        CHECK(result.notStarted);
        CHECK_THAT(result.error, ContainsSubstring("tool.log"));
        CHECK_FALSE(fs::exists(dir.file("seen.txt")));
    }
}

TEST_CASE("A step whose channel is already cancelled is not started", "[tools][process]") {
    const test::TempDir dir;
    ProgressChannel cancel;
    cancel.cancel();

    const ToolStepResult result =
        runToolStep(fakeStep({"args", "seen.txt"}), dir.path(), dir.file("tool.log"), &cancel);

    CHECK(result.cancelled);
    CHECK_FALSE(result.succeeded());
    CHECK_FALSE(fs::exists(dir.file("seen.txt")));
}

TEST_CASE("Steps that Windows runs through cmd are recognised, checked and quoted",
          "[tools][process]") {
    CHECK(runsThroughCmd("C:/Tools/stitch.bat"));
    CHECK(runsThroughCmd("C:\\Tools\\STITCH.CMD"));
    CHECK(runsThroughCmd("cmd.exe"));
    CHECK(runsThroughCmd("CMD"));
    CHECK_FALSE(runsThroughCmd("C:/Tools/enfuse.exe"));
    CHECK_FALSE(runsThroughCmd("C:/bat/enfuse"));
    CHECK_FALSE(runsThroughCmd(".bat"));
    CHECK_FALSE(runsThroughCmd("cmdline.exe"));

    CHECK_FALSE(cmdStepProblem({"C:/Tools/stitch.bat", "frame-001.tif", "two words"}));
    for (const std::string bad :
         {"50%", "a^b", "a&b", "a|b", "<in", ">out", "\"", "wow!", "a\nb", "a\rb"}) {
        INFO(bad);
        const auto problem = cmdStepProblem({"C:/Tools/stitch.bat", "frame-001.tif", bad});
        REQUIRE(problem);
        CHECK_THAT(*problem, ContainsSubstring(bad));
    }
    CHECK(cmdStepProblem({"C:/A&B/stitch.bat"}));

    CHECK(cmdArguments({"C:/Tools/stitch.bat", "frame-001.tif", "two words", "", "a=b"}) ==
          "/d /s /c \"\"C:\\Tools\\stitch.bat\" frame-001.tif \"two words\" \"\" \"a=b\"\"");
}

#ifdef _WIN32
TEST_CASE("A batch file with a metacharacter in an argument is not started",
          "[tools][process][windows]") {
    const test::TempDir dir;
    const fs::path batch = dir.file("step.bat");
    std::ofstream(batch, std::ios::binary) << "@echo off\r\necho ran> ran.txt\r\n";
    const fs::path log = dir.file("tool.log");

    const ToolStepResult result =
        runToolStep({textOf(batch), "frame-001.tif", "50%"}, dir.path(), log, nullptr);

    CHECK(result.notStarted);
    CHECK_THAT(result.error, ContainsSubstring("\"50%\"") && ContainsSubstring("'%'"));
    CHECK_FALSE(fs::exists(dir.file("ran.txt")));
}

TEST_CASE("A batch file runs through cmd with its arguments", "[tools][process][windows]") {
    const test::TempDir dir;
    const fs::path batch = dir.file("step.bat");
    std::ofstream(batch, std::ios::binary) << "@echo off\r\necho %~1> seen.txt\r\n";

    const ToolStepResult result =
        runToolStep({textOf(batch), "two words"}, dir.path(), dir.file("tool.log"), nullptr);

    REQUIRE(result.succeeded());
    CHECK(linesOf(contentsOf(dir.file("seen.txt"))) == Strings{"two words"});
}
#endif

TEST_CASE("Cancelling stops a running step within a few seconds", "[tools][process][slow]") {
    using Clock = std::chrono::steady_clock;
    const test::TempDir dir;
    const fs::path log = dir.file("tool.log");
    ProgressChannel cancel;

    // Windows console programs ignore the request to terminate, so both may take the 2 s grace.
    Strings args{"sleep", "60"};
    auto atLeast = std::chrono::seconds(0);
    SECTION("A program that ends when asked") {}
    SECTION("A program that ignores the request is killed after the grace") {
        args.push_back("ignore-terminate");
        atLeast = std::chrono::seconds(2);
    }

    const auto start = Clock::now();
    std::jthread canceller([&cancel] {
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        cancel.cancel();
    });
    const ToolStepResult result = runToolStep(fakeStep(args), dir.path(), log, &cancel);
    const auto took = Clock::now() - start;

    CHECK(result.cancelled);
    CHECK_FALSE(result.succeeded());
    CHECK_FALSE(result.crashed);
    CHECK(took >= atLeast);
    CHECK(took < std::chrono::seconds(6));
    CHECK_THAT(contentsOf(log), ContainsSubstring("sleeping") && ContainsSubstring("== Cancelled"));
}

TEST_CASE("A step run on a worker thread is cancelled from the main thread",
          "[tools][process][slow]") {
    using Clock = std::chrono::steady_clock;
    const test::TempDir dir;
    const fs::path log = dir.file("tool.log");
    ProgressChannel cancel;
    ToolStepResult result;

    const auto start = Clock::now();
    {
        std::jthread worker(
            [&] { result = runToolStep(fakeStep({"sleep", "60"}), dir.path(), log, &cancel); });
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        cancel.cancel();
    }
    const auto took = Clock::now() - start;

    CHECK(result.cancelled);
    CHECK_FALSE(result.succeeded());
    CHECK(took < std::chrono::seconds(6));
    CHECK_THAT(contentsOf(log), ContainsSubstring("== Cancelled"));
}

#ifndef _WIN32
TEST_CASE("Cancelling also ends the children of the program", "[tools][process][slow]") {
    using Clock = std::chrono::steady_clock;
    const test::TempDir dir;
    const fs::path pidFile = dir.file("child.pid");
    ProgressChannel cancel;

    std::jthread canceller([&cancel, &pidFile] {
        const auto giveUp = Clock::now() + std::chrono::seconds(10);
        while (!fs::exists(pidFile) && Clock::now() < giveUp) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        // Let the shell finish writing the number.
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        cancel.cancel();
    });
    const ToolStepResult result =
        runToolStep({"/bin/sh", "-c", "sleep 30 & echo $! > child.pid; wait"}, dir.path(),
                    dir.file("tool.log"), &cancel);
    canceller.join();

    CHECK(result.cancelled);
    const std::string pidText = contentsOf(pidFile);
    REQUIRE_FALSE(pidText.empty());
    const auto childPid = static_cast<pid_t>(std::stol(pidText));
    REQUIRE(childPid > 0);

    // The child, a member of the step's process group, is gone; it may still be reaped by init.
    bool gone = false;
    const auto giveUp = Clock::now() + std::chrono::seconds(3);
    while (!gone && Clock::now() < giveUp) {
        gone = ::kill(childPid, 0) != 0 && errno == ESRCH;
        if (!gone) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }
    CHECK(gone);
}
#endif
