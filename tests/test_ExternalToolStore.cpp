#include "support/TempDir.h"

#include <ExternalTools.h>

#include <QLockFile>
#include <QString>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#ifdef __unix__
#include <unistd.h>
#endif

using namespace arraw;
namespace fs = std::filesystem;

namespace {

/// @brief Reads a whole file.
std::string slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// @brief Writes a whole file, creating its directory.
void spit(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}

/// @brief Makes a custom tool whose suffix tells it apart.
ExternalTool tool(const std::string& name, const std::string& suffix = "-x") {
    ExternalTool result;
    result.name = name;
    result.resultSuffix = suffix;
    result.steps = {{{"prog", "{inputs}", "{output}"}}};
    return result;
}

/// @brief Runs a call and gives the problem it threw, or nothing.
template <typename F> std::optional<ExternalToolProblem> problemOf(F&& call) {
    try {
        call();
    } catch (const ExternalToolError& error) {
        return error.problem();
    }
    return std::nullopt;
}

/// @brief Finds a tool of the catalog by name.
const ExternalTool* find(const ExternalToolCatalog& catalog, const std::string& name) {
    const auto it = std::ranges::find(catalog.tools, name, &ExternalTool::name);
    return it == catalog.tools.end() ? nullptr : &*it;
}

/// @brief The user's tools of a catalog: those that are not built in.
std::vector<std::string> userNames(const ExternalToolCatalog& catalog) {
    std::vector<std::string> names;
    for (const ExternalTool& candidate : catalog.tools) {
        if (!candidate.builtIn) {
            names.push_back(candidate.name);
        }
    }
    return names;
}

constexpr const char* newerFile =
    R"({"arraw": "external-tools", "version": 2, "tools": [{"name": "Keep", "suffix": "-k", "steps": [["p", "{output}"]], "novel": true}]})";

} // namespace

TEST_CASE("A missing file reads as the built-ins alone and is not created", "[tools][store]") {
    const test::TempDir dir;
    const ExternalToolStore store(dir.file("config"));
    const ExternalToolCatalog catalog = store.read();
    CHECK(catalog.state == ExportPresetFileState::Missing);
    CHECK(catalog.tools.size() == builtInExternalTools().size());
    CHECK(userNames(catalog).empty());
    CHECK(catalog.unusable.empty());
    CHECK(catalog.searchPaths.empty());
    CHECK_FALSE(catalog.workRoot);
    CHECK_FALSE(fs::exists(dir.file("config")));
    CHECK(store.file() == dir.file("config") / "external-tools.json");
    CHECK_FALSE(store.load("anything"));
    CHECK(store.load("HUGIN-panorama"));
}

TEST_CASE("Save creates the file; load finds the tool whatever the case", "[tools][store]") {
    const test::TempDir dir;
    ExternalToolStore store(dir.path() / "a" / "b");
    store.save(tool("My Stitcher", "-mine"));
    CHECK(fs::is_regular_file(store.file()));
    CHECK_FALSE(fs::exists(store.file().string() + ".lock"));

    const auto found = store.load("  my STITCHER ");
    REQUIRE(found);
    CHECK(found->name == "My Stitcher");
    CHECK(found->resultSuffix == "-mine");
    CHECK_FALSE(found->builtIn);
    CHECK_FALSE(store.load("my"));

    // A name that folds alike replaces the tool and takes the new spelling.
    store.save(tool("my stitcher", "-again"));
    const ExternalToolCatalog catalog = store.read();
    CHECK(catalog.state == ExportPresetFileState::Read);
    REQUIRE(userNames(catalog) == std::vector<std::string>{"my stitcher"});
    CHECK(find(catalog, "my stitcher")->resultSuffix == "-again");

    ExternalTool invalid = tool("Bad");
    invalid.steps.clear();
    CHECK(problemOf([&] { store.save(invalid); }) == ExternalToolProblem::InvalidTool);
    CHECK(problemOf([&] { store.save(tool(" ")); }) == ExternalToolProblem::InvalidTool);
}

TEST_CASE("The file lists tools by folded name and keeps what it does not know", "[tools][store]") {
    const test::TempDir dir;
    ExternalToolStore store(dir.path());
    spit(store.file(),
         R"({"arraw": "external-tools", "version": 1, "more": [1], "tools": [
             {"name": "Future", "kind": "teleport", "steps": [["x"]]},
             {"name": "Mine", "suffix": "-m", "steps": [["p", "{output}"]], "note": "yes"}]})");
    const ExternalToolCatalog before = store.read();
    REQUIRE(before.unusable.size() == 1);
    CHECK(before.unusable[0].name == "Future");
    CHECK(problemOf([&] { store.save(tool("future")); }) == ExternalToolProblem::Unusable);
    CHECK(problemOf([&] { (void)store.load("Future"); }) == ExternalToolProblem::Unusable);

    store.save(tool("alpha"));
    store.save(tool("mine", "-new"));
    const std::string text = slurp(store.file());
    CHECK(text.find("\"more\"") != std::string::npos);
    CHECK(text.find("\"teleport\"") != std::string::npos);
    CHECK(text.find("\"note\"") != std::string::npos);
    CHECK(userNames(store.read()) == std::vector<std::string>{"alpha", "mine"});

    store.remove("Future");
    CHECK(store.read().unusable.empty());
    CHECK(problemOf([&] { store.remove("Nothing"); }) == ExternalToolProblem::NotFound);
}

TEST_CASE("Saving with replacing renames in place and keeps unknown keys", "[tools][store]") {
    const test::TempDir dir;
    ExternalToolStore store(dir.path());
    spit(store.file(),
         R"({"arraw": "external-tools", "version": 1, "tools": [
             {"name": "Alpha", "suffix": "-a", "steps": [["p", "{output}"]]},
             {"name": "Mine", "suffix": "-m", "steps": [["p", "{output}"]], "note": "yes"},
             {"name": "Zulu", "suffix": "-z", "steps": [["p", "{output}"]]},
             {"name": "Future", "kind": "teleport", "steps": [["x"]]}]})");
    store.save(tool("Renamed", "-r"), "mine");
    CHECK(userNames(store.read()) == std::vector<std::string>{"Alpha", "Renamed", "Zulu"});
    const std::string text = slurp(store.file());
    CHECK(text.find("\"note\"") != std::string::npos);
    CHECK(text.find("\"Mine\"") == std::string::npos);
    CHECK(text.find("\"Future\"") != std::string::npos);

    // Only the case may change; the entry is not its own rival.
    store.save(tool("RENAMED", "-r"), "Renamed");
    CHECK(userNames(store.read()) == std::vector<std::string>{"Alpha", "RENAMED", "Zulu"});

    const std::string unchanged = slurp(store.file());
    CHECK(problemOf([&] { store.save(tool("alpha"), "Zulu"); }) == ExternalToolProblem::NameTaken);
    CHECK(problemOf([&] { store.save(tool("X"), "Nothing"); }) == ExternalToolProblem::NotFound);
    CHECK(problemOf([&] { store.save(tool("X"), builtInExternalTools().front().name); }) ==
          ExternalToolProblem::BuiltIn);
    CHECK(problemOf([&] { store.save(tool(builtInExternalTools().front().name), "Zulu"); }) ==
          ExternalToolProblem::BuiltIn);
    CHECK(problemOf([&] { store.save(tool("X"), "future"); }) == ExternalToolProblem::Unusable);
    CHECK(problemOf([&] { store.save(tool(""), "Zulu"); }) == ExternalToolProblem::InvalidTool);
    CHECK(slurp(store.file()) == unchanged);
}

TEST_CASE("A built-in cannot be saved over or removed", "[tools][store]") {
    const test::TempDir dir;
    ExternalToolStore store(dir.path());
    const std::string name = builtInExternalTools().front().name;
    std::string upper = name;
    std::ranges::transform(upper, upper.begin(), [](char c) {
        return static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    });

    CHECK(problemOf([&] { store.save(tool(name)); }) == ExternalToolProblem::BuiltIn);
    CHECK(problemOf([&] { store.save(tool(upper)); }) == ExternalToolProblem::BuiltIn);
    CHECK(problemOf([&] { store.remove(name); }) == ExternalToolProblem::BuiltIn);
    CHECK_FALSE(fs::exists(store.file()));

    // A tool of the file with a built-in's name is shadowed: listed, but never the one found.
    spit(store.file(), R"({"arraw": "external-tools", "version": 1, "tools": [
        {"name": ")" + name +
                           R"(", "suffix": "-file", "steps": [["p", "{output}"]]}]})");
    const ExternalToolCatalog catalog = store.read();
    const auto shadowed = std::ranges::count_if(
        catalog.tools, [&](const ExternalTool& t) { return t.name == name && t.shadowed; });
    CHECK(shadowed == 1);
    const auto loaded = store.load(name);
    REQUIRE(loaded);
    CHECK(loaded->builtIn);
    CHECK_FALSE(loaded->shadowed);
    // The file's tool can be removed; the built-in then cannot.
    store.remove(name);
    CHECK(userNames(store.read()).empty());
    CHECK(problemOf([&] { store.remove(name); }) == ExternalToolProblem::BuiltIn);
}

TEST_CASE("A newer or unreadable file is never written", "[tools][store]") {
    const test::TempDir dir;
    ExternalToolStore store(dir.path());
    spit(store.file(), newerFile);
    CHECK(store.read().state == ExportPresetFileState::Newer);
    CHECK(find(store.read(), "Keep"));
    CHECK(problemOf([&] { store.save(tool("New")); }) == ExternalToolProblem::NewerFile);
    CHECK(problemOf([&] { store.remove("Keep"); }) == ExternalToolProblem::NewerFile);
    CHECK(problemOf([&] { (void)store.setAside(); }) == ExternalToolProblem::NewerFile);
    CHECK(slurp(store.file()) == newerFile);

    fs::remove(store.file());
    CHECK(problemOf([&] { (void)store.setAside(); }) == ExternalToolProblem::NotFound);
    spit(store.file(), "not json at all");
    const ExternalToolCatalog catalog = store.read();
    CHECK(catalog.state == ExportPresetFileState::Unreadable);
    CHECK_FALSE(catalog.problem.empty());
    CHECK(catalog.tools.size() == builtInExternalTools().size());
    CHECK(problemOf([&] { store.save(tool("New")); }) == ExternalToolProblem::UnreadableFile);
    CHECK(problemOf([&] { store.remove("New"); }) == ExternalToolProblem::UnreadableFile);
    CHECK(slurp(store.file()) == "not json at all");

    const fs::path first = store.setAside();
    CHECK(first.filename().string().starts_with("external-tools.unreadable-"));
    CHECK(first.extension() == ".json");
    CHECK(slurp(first) == "not json at all");
    CHECK_FALSE(fs::exists(store.file()));
    store.save(tool("Fresh"));
    CHECK(find(store.read(), "Fresh"));
    CHECK(problemOf([&] { (void)store.setAside(); }) == ExternalToolProblem::NotUnreadable);

    // Another file set aside within the same second takes another name.
    fs::remove(store.file());
    spit(store.file(), "[1]");
    const fs::path second = store.setAside();
    CHECK(second != first);
    CHECK(slurp(first) == "not json at all");
}

TEST_CASE("Two stores do not lose each other's saves", "[tools][store]") {
    const test::TempDir dir;
    ExternalToolStore first(dir.path());
    ExternalToolStore second(dir.path());
    first.save(tool("a1"));
    second.save(tool("b1"));
    first.save(tool("a2"));
    second.save(tool("b2"));
    CHECK(userNames(first.read()) == std::vector<std::string>{"a1", "a2", "b1", "b2"});

    std::atomic<int> failures = 0;
    const auto run = [&](char tag) {
        ExternalToolStore store(dir.path());
        for (int i = 0; i < 8; ++i) {
            try {
                store.save(tool(std::string(1, tag) + "t" + std::to_string(i)));
            } catch (const std::exception&) {
                ++failures;
            }
        }
    };
    std::thread one(run, 'x');
    std::thread two(run, 'y');
    one.join();
    two.join();
    CHECK(failures == 0);
    CHECK(userNames(first.read()).size() == 4 + 16);
}

TEST_CASE("The search paths of this platform are read", "[tools][store]") {
    const test::TempDir dir;
    const ExternalToolStore store(dir.path());
    const std::string mine = dir.path().generic_string() + "/mine";
    const std::string other = "/not/this/platform";
    const std::string key =
#if defined(_WIN32)
        "windows";
#elif defined(__APPLE__)
        "macos";
#else
        "linux";
#endif
    std::string searchPaths = R"("searchPaths": {")" + key + R"(": [")" + mine + R"(", "rel/bin"])";
    for (const char* platform : {"linux", "windows", "macos"}) {
        if (key != platform) {
            searchPaths += std::string(R"(, ")") + platform + R"(": [")" + other + R"("])";
        }
    }
    searchPaths += "}";
    spit(store.file(), R"({"arraw": "external-tools", "version": 1, )" + searchPaths +
                           R"(, "workRoot": "scratch"})");
    const ExternalToolCatalog catalog = store.read();
    CHECK(catalog.state == ExportPresetFileState::Read);
    // A relative folder is taken from the configuration directory.
    CHECK(catalog.searchPaths == std::vector<fs::path>{fs::path(mine), dir.path() / "rel/bin"});
    REQUIRE(catalog.workRoot);
    CHECK(*catalog.workRoot == dir.path() / "scratch");

    // A write keeps the other platforms' lists and the work root.
    ExternalToolStore writer(dir.path());
    writer.save(tool("Mine"));
    const std::string text = slurp(store.file());
    CHECK(text.find(other) != std::string::npos);
    CHECK(text.find("\"scratch\"") != std::string::npos);
    CHECK(store.read().searchPaths == catalog.searchPaths);
}

TEST_CASE("The file is read in folded-name order, and a write keeps the relative order",
          "[tools][store]") {
    const test::TempDir dir;
    ExternalToolStore store(dir.path());
    spit(store.file(),
         R"({"arraw": "external-tools", "version": 1, "tools": [
             {"name": "zeta", "suffix": "-z", "steps": [["p", "{output}"]]},
             {"name": "Yodel", "kind": "teleport", "steps": [["x"]]},
             {"name": "Alpha", "suffix": "-a", "steps": [["p", "{output}"]]},
             {"name": "beta", "kind": "teleport", "steps": [["x"]]}]})");
    const auto unusableNames = [&] {
        std::vector<std::string> names;
        for (const UnusableExternalTool& unusable : store.read().unusable) {
            names.push_back(unusable.name);
        }
        return names;
    };
    CHECK(userNames(store.read()) == std::vector<std::string>{"Alpha", "zeta"});
    CHECK(unusableNames() == std::vector<std::string>{"beta", "Yodel"});
    // The built-ins stay first.
    CHECK(store.read().tools.front().builtIn);

    store.save(tool("Middle"));
    CHECK(userNames(store.read()) == std::vector<std::string>{"Alpha", "Middle", "zeta"});
    CHECK(unusableNames() == std::vector<std::string>{"beta", "Yodel"});
}

TEST_CASE("A held lock makes a write or a set-aside Busy", "[tools][store]") {
    const test::TempDir dir;
    ExternalToolStore store(dir.path());
    store.save(tool("Before"));
    const QString lockPath = QString::fromStdU16String(store.file().u16string()) + ".lock";
    {
        QLockFile held(lockPath);
        REQUIRE(held.tryLock(100));
        const std::string before = slurp(store.file());
        CHECK(problemOf([&] { store.save(tool("Blocked")); }) == ExternalToolProblem::Busy);
        CHECK(slurp(store.file()) == before);
    }
    store.save(tool("After"));
    CHECK(find(store.read(), "After"));

    spit(store.file(), "not json at all");
    {
        QLockFile held(lockPath);
        REQUIRE(held.tryLock(100));
        CHECK(problemOf([&] { (void)store.setAside(); }) == ExternalToolProblem::Busy);
        CHECK(slurp(store.file()) == "not json at all");
    }
    CHECK_FALSE(store.setAside().empty());
}

TEST_CASE("An unwritable directory gives WriteFailed and leaves the old file", "[tools][store]") {
#ifdef __unix__
    if (geteuid() == 0) {
        SKIP("root can write anywhere");
    }
    const test::TempDir dir;
    ExternalToolStore store(dir.path());
    store.save(tool("Old", "-old"));
    const std::string before = slurp(store.file());
    fs::permissions(dir.path(), fs::perms::owner_read | fs::perms::owner_exec);
    const auto problem = problemOf([&] { store.save(tool("New")); });
    fs::permissions(dir.path(), fs::perms::owner_all);
    CHECK(problem == ExternalToolProblem::WriteFailed);
    CHECK(slurp(store.file()) == before);
#else
    SKIP("permissions are checked on Unix only");
#endif
}
