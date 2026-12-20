#include "ExternalToolsJson.h"
#include "support/Fixtures.h"

#include <Diagnostics.h>
#include <ExportPresets.h>
#include <ExternalTools.h>

#include <QJsonArray>
#include <QJsonDocument>

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace arraw;
namespace fs = std::filesystem;

namespace {

/// @brief Reads a whole file.
std::string slurp(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

/// @brief Wraps tools in a version 1 file.
std::string fileOf(const std::string& tools) {
    return R"({"arraw": "external-tools", "version": 1, "tools": [)" + tools + "]}";
}

/// @brief Gives a tool entry that is valid, with extra keys put in front of the steps.
std::string toolJson(const std::string& name, const std::string& extra = {},
                     const std::string& suffix = "-x") {
    return R"({"name": ")" + name + R"(", "suffix": ")" + suffix + R"(", )" + extra +
           R"("steps": [["prog", "{inputs}", "{output}"]]})";
}

/// @brief Reads text with a collecting log.
ParsedTools parse(const std::string& text, CollectedDiagnostics& log) {
    return readExternalTools(text, log, fs::path("external-tools.json"));
}

/// @brief Counts the log's entries of a notice.
std::size_t count(const CollectedDiagnostics& log, Notice notice) {
    return static_cast<std::size_t>(std::ranges::count_if(
        log.entries(), [&](const Diagnostic& d) { return d.notice == notice; }));
}

/// @brief Gives the tool called a name, or null.
const ExternalTool* find(const ParsedTools& parsed, const std::string& name) {
    for (const ToolEntry& entry : parsed.entries) {
        if (entry.tool && entry.tool->name == name) {
            return &*entry.tool;
        }
    }
    return nullptr;
}

/// @brief Gives the reason an entry is unusable, or empty if it is usable or absent.
std::string reasonOf(const ParsedTools& parsed, const std::string& name) {
    for (const ToolEntry& entry : parsed.entries) {
        if (entry.name == name) {
            return entry.reason;
        }
    }
    return {};
}

QJsonObject objectOf(const std::string& text) {
    return QJsonDocument::fromJson(QByteArray::fromStdString(text)).object();
}

/// @brief Checks that two tools agree in every field, every step included.
void checkSameTool(const ExternalTool& actual, const ExternalTool& expected) {
    CHECK(actual.name == expected.name);
    CHECK(actual.kind == expected.kind);
    CHECK(actual.resultSuffix == expected.resultSuffix);
    CHECK(actual.resultExtension == expected.resultExtension);
    CHECK(actual.modes == expected.modes);
    CHECK(actual.defaultMode == expected.defaultMode);
    CHECK(actual.linearDepth == expected.linearDepth);
    CHECK(actual.builtIn == expected.builtIn);
    REQUIRE(actual.steps.size() == expected.steps.size());
    for (std::size_t i = 0; i < expected.steps.size(); ++i) {
        CHECK(actual.steps[i].argv == expected.steps[i].argv);
    }
}

} // namespace

TEST_CASE("A file written and read back is the same", "[tools][json]") {
    ExternalTool zebra;
    zebra.name = "zebra";
    zebra.kind = ExternalToolKind::FocusStack;
    zebra.resultSuffix = "-z";
    zebra.resultExtension = "png";
    zebra.modes = {FrameMode::IgnoreSettings, FrameMode::Linear};
    zebra.defaultMode = FrameMode::Linear;
    zebra.linearDepth = 16;
    zebra.steps = {{{"prog", "-o", "{output}", "{inputs}"}}, {{"other", "{{x}}", "{workdir}"}}};
    ExternalTool apple;
    apple.name = "Apple";
    apple.resultSuffix = "-a";
    apple.steps = {{{"cp", "{first}", "{output}"}}};

    ParsedTools parsed;
    parsed.entries.push_back(toolEntry(zebra, nullptr));
    parsed.entries.push_back(toolEntry(apple, nullptr));
    parsed.searchPaths["linux"] = {"/opt/bin"};
    parsed.workRoot = "/var/tmp/arraw";

    const std::string text = writeExternalTools(parsed);
    CollectedDiagnostics log;
    const ParsedTools again = parse(text, log);
    CHECK(log.entries().empty());
    CHECK(again.state == ExportPresetFileState::Read);
    CHECK(again.version == externalToolsVersion);
    REQUIRE(again.entries.size() == 2);
    CHECK(again.entries[0].name == "Apple"); // Name order, not the order written.
    CHECK(again.entries[1].name == "zebra");
    const ExternalTool* read = find(again, "zebra");
    REQUIRE(read != nullptr);
    checkSameTool(*read, zebra);
    const ExternalTool* readApple = find(again, "Apple");
    REQUIRE(readApple != nullptr);
    checkSameTool(*readApple, apple);
    CHECK(again.searchPaths.at("linux") == std::vector<std::string>{"/opt/bin"});
    CHECK(again.workRoot == "/var/tmp/arraw");
    CHECK(writeExternalTools(again) == text);

    const QJsonObject root = objectOf(text);
    CHECK(root.value("arraw") == "external-tools");
    CHECK(root.value("version") == externalToolsVersion);
}

TEST_CASE("Absent modes, extension and depth read as the version-1 defaults", "[tools][json]") {
    CollectedDiagnostics log;
    const ParsedTools parsed = parse(fileOf(toolJson("Bare")), log);
    CHECK(log.entries().empty());
    const ExternalTool* tool = find(parsed, "Bare");
    REQUIRE(tool != nullptr);
    // Frozen: these are version 1's, whatever the struct's defaults later become.
    CHECK(tool->modes == std::vector<FrameMode>{FrameMode::ApplySettings});
    CHECK(tool->defaultMode == FrameMode::ApplySettings);
    CHECK(tool->resultExtension == "tif");
    CHECK(tool->linearDepth == 32);
    CHECK(tool->kind == ExternalToolKind::Custom);

    SECTION("an absent default mode is the first accepted mode") {
        const ParsedTools two =
            parse(fileOf(toolJson("Two", R"("modes": ["linear", "original"], )")), log);
        const ExternalTool* two1 = find(two, "Two");
        REQUIRE(two1 != nullptr);
        CHECK(two1->defaultMode == FrameMode::Linear);
        CHECK(log.entries().empty());
    }
}

TEST_CASE("An unknown key is reported and kept on write", "[tools][json]") {
    CollectedDiagnostics log;
    const ParsedTools parsed = parse(
        R"({"arraw": "external-tools", "version": 1, "future": {"a": 1},
            "searchPaths": {"bsd": ["/x"], "linux": ["/y"]},
            "tools": [)" +
            toolJson("Keep", R"("timeout": 30, )") + "]}",
        log);
    CHECK(count(log, Notice::SettingUnknown) == 3);
    REQUIRE(find(parsed, "Keep") != nullptr);

    const QJsonObject written = objectOf(writeExternalTools(parsed));
    CHECK(written.value("future").toObject().value("a") == 1);
    CHECK(written.value("searchPaths").toObject().value("bsd").toArray().at(0) == "/x");
    CHECK(written.value("searchPaths").toObject().value("linux").toArray().at(0) == "/y");
    CHECK(written.value("tools").toArray().at(0).toObject().value("timeout") == 30);

    SECTION("a replaced tool keeps the unknown keys of the one it replaces") {
        ExternalTool changed = *find(parsed, "Keep");
        changed.resultSuffix = "-new";
        const ToolEntry replacement = toolEntry(changed, &parsed.entries[0]);
        CHECK(replacement.raw.toObject().value("timeout") == 30);
        CHECK(replacement.raw.toObject().value("suffix") == "-new");
    }
}

TEST_CASE("An unusable tool is kept verbatim", "[tools][json]") {
    const std::vector<std::pair<std::string, std::string>> bad{
        {R"({"name": "NoOutput", "suffix": "-x", "steps": [["prog"]]})", "NoOutput"},
        {R"({"name": "Lone", "suffix": "-x", "steps": [["prog", "{", "{output}"]]})", "Lone"},
        {toolJson("Mode", R"("modes": ["sepia"], )"), "Mode"},
        {toolJson("Default", R"("modes": ["linear"], "defaultMode": "original", )"), "Default"},
        {toolJson("Kind", R"("kind": "mosaic", )"), "Kind"},
        {toolJson("Depth", R"("linearDepth": 24, )"), "Depth"},
        {toolJson("Shape", R"("linearDepth": "32", )"), "Shape"},
        {R"({"name": "Steps", "suffix": "-x", "steps": "prog"})", "Steps"},
        {R"({"name": "Nul", "suffix": "-x", "steps": [["prog", "a\u0000b", "{output}"]]})", "Nul"},
        {R"({"name": "NoSuffix", "steps": [["prog", "{output}"]]})", "NoSuffix"},
        {R"({"name": "  ", "suffix": "-x"})", ""},
        {R"({"name": "a\u0007b", "suffix": "-x"})", ""},
        {R"({"suffix": "-x"})", ""},
        {R"(17)", ""}};
    std::string entries = toolJson("Zed") + ", " + toolJson("Good");
    for (const auto& [json, name] : bad) {
        entries += ", " + json;
    }
    CollectedDiagnostics log;
    const ParsedTools parsed = parse(fileOf(entries), log);
    CHECK(count(log, Notice::ExternalToolUnusable) == bad.size());
    REQUIRE(parsed.entries.size() == bad.size() + 2);
    CHECK(find(parsed, "Good") != nullptr);
    for (std::size_t i = 0; i < bad.size(); ++i) {
        INFO(bad[i].first);
        const ToolEntry& entry = parsed.entries[i + 2];
        CHECK_FALSE(entry.tool);
        CHECK_FALSE(entry.reason.empty());
    }
    CHECK_THAT(reasonOf(parsed, "Mode"), Catch::Matchers::ContainsSubstring("sepia"));
    CHECK_THAT(reasonOf(parsed, "NoOutput"), Catch::Matchers::ContainsSubstring("{output}"));
    CHECK_THAT(reasonOf(parsed, "Nul"), Catch::Matchers::ContainsSubstring("NUL"));

    const QJsonArray written = objectOf(writeExternalTools(parsed)).value("tools").toArray();
    REQUIRE(written.size() == static_cast<qsizetype>(bad.size() + 2));
    // Entries without a valid name come last; the others are in name order.
    std::vector<bool> named;
    for (const QJsonValue entry : written) {
        named.push_back(
            entry.isObject() && entry.toObject().value("name").isString() &&
            normalizedPresetName(entry.toObject().value("name").toString().toStdString()));
    }
    CHECK(std::ranges::is_sorted(named, std::greater<>()));
    CHECK(std::ranges::count(named, true) == 12);
    CHECK(written.at(0).toObject().value("name") == "Default");
    CHECK(written.at(11).toObject().value("name") == "Zed");
    for (const auto& [json, name] : bad) {
        const QJsonValue original =
            QJsonDocument::fromJson("[" + QByteArray::fromStdString(json) + "]").array().at(0);
        CHECK(std::ranges::find(written, original) != written.end());
    }
}

TEST_CASE("Names that fold alike: the first is used", "[tools][json]") {
    CollectedDiagnostics log;
    const ParsedTools parsed =
        parse(fileOf(toolJson("Stitch", {}, "-first") + ", " + toolJson("STITCH", {}, "-second") +
                     ", " + toolJson("Cafe\\u0301", {}, "-first") + ", " +
                     toolJson("Caf\\u00e9", {}, "-second")),
              log);
    REQUIRE(parsed.entries.size() == 4);
    CHECK(parsed.entries[0].tool);
    CHECK_FALSE(parsed.entries[1].tool);
    CHECK(parsed.entries[1].reason == "duplicate name");
    CHECK(parsed.entries[2].tool);
    CHECK_FALSE(parsed.entries[3].tool);
    CHECK(count(log, Notice::ExternalToolUnusable) == 2);
    CHECK(parsed.entries[2].name == "Caf\xC3\xA9"); // Stored normalised.

    // Writing and reading again keeps the same entries in use.
    CollectedDiagnostics again;
    const ParsedTools reread = parse(writeExternalTools(parsed), again);
    REQUIRE(find(reread, "Stitch") != nullptr);
    CHECK(find(reread, "Stitch")->resultSuffix == "-first");
    CHECK(reasonOf(reread, "STITCH") == "duplicate name");
    const ExternalTool* cafe = find(reread, "Caf\xC3\xA9");
    REQUIRE(cafe != nullptr);
    CHECK(cafe->resultSuffix == "-first");
}

TEST_CASE("Names that fold alike: an unusable first leaves neither in use", "[tools][json]") {
    CollectedDiagnostics log;
    const ParsedTools parsed =
        parse(fileOf(toolJson("Merge", R"("kind": "mosaic", )") + ", " + toolJson("MERGE")), log);
    REQUIRE(parsed.entries.size() == 2);
    CHECK_FALSE(parsed.entries[0].tool);
    CHECK_FALSE(parsed.entries[1].tool);

    CollectedDiagnostics again;
    const ParsedTools reread = parse(writeExternalTools(parsed), again);
    REQUIRE(reread.entries.size() == 2);
    CHECK_FALSE(reread.entries[0].tool);
    CHECK_FALSE(reread.entries[1].tool);
}

TEST_CASE("A newer file is read with a warning", "[tools][json]") {
    CollectedDiagnostics log;
    const ParsedTools parsed = parse(
        R"({"arraw": "external-tools", "version": 2, "tools": [)" + toolJson("Old") + "]}", log);
    CHECK(parsed.state == ExportPresetFileState::Newer);
    CHECK(parsed.version == 2);
    CHECK(count(log, Notice::NewerSettingsVersion) == 1);
    CHECK(find(parsed, "Old") != nullptr);
}

TEST_CASE("Unreadable files read as no tools", "[tools][json]") {
    const std::string big(maxToolsFileSize + 1, ' ');
    for (const std::string& text :
         {std::string("not json"), std::string("[]"), std::string(R"({"arraw": 1, "version": 1})"),
          std::string(R"({"arraw": "export-presets", "version": 1, "tools": []})"),
          std::string(R"({"arraw": "external-tools", "tools": []})"),
          std::string(R"({"arraw": "external-tools", "version": 0, "tools": []})"),
          std::string(R"({"arraw": "external-tools", "version": 1.5, "tools": []})"),
          std::string(R"({"arraw": "external-tools", "version": "1", "tools": []})"),
          std::string(R"({"arraw": "external-tools", "version": 1, "tools": {}})"), big}) {
        INFO(text.substr(0, 60));
        CollectedDiagnostics log;
        const ParsedTools parsed = parse(text, log);
        CHECK(parsed.state == ExportPresetFileState::Unreadable);
        CHECK_FALSE(parsed.problem.empty());
        CHECK(parsed.entries.empty());
        CHECK(count(log, Notice::ExternalToolsUnreadable) == 1);
    }
}

TEST_CASE("An empty or blank file is no tools, and a file without a list too", "[tools][json]") {
    for (const std::string& text : {std::string(), std::string("  \n\t "),
                                    std::string(R"({"arraw": "external-tools", "version": 1})")}) {
        CollectedDiagnostics log;
        const ParsedTools parsed = parse(text, log);
        CHECK(parsed.state == ExportPresetFileState::Read);
        CHECK(parsed.entries.empty());
        CHECK(log.entries().empty());
    }
}

TEST_CASE("Malformed search paths and work root are reported, not used, and kept on write",
          "[tools][json]") {
    const std::string text =
        R"({"arraw": "external-tools", "version": 1, "workRoot": 5,
            "searchPaths": {"linux": ["/a", 3, ""], "windows": "C:\\x", "macos": ["/m"]}})";
    CollectedDiagnostics log;
    ParsedTools parsed = parse(text, log);
    CHECK(count(log, Notice::SettingMalformed) == 3);
    CHECK_FALSE(parsed.workRoot);
    CHECK_FALSE(parsed.searchPaths.contains("linux"));
    CHECK_FALSE(parsed.searchPaths.contains("windows"));
    CHECK(parsed.searchPaths.at("macos") == std::vector<std::string>{"/m"});

    const QJsonObject input = objectOf(text);
    const QJsonObject written = objectOf(writeExternalTools(parsed));
    CHECK(written.value("workRoot") == input.value("workRoot"));
    CHECK(written.value("searchPaths") == input.value("searchPaths"));

    SECTION("values that are set afterwards replace the malformed ones") {
        parsed.workRoot = "/work";
        parsed.searchPaths["windows"] = {"C:\\tools"};
        const QJsonObject replaced = objectOf(writeExternalTools(parsed));
        CHECK(replaced.value("workRoot") == "/work");
        const QJsonObject paths = replaced.value("searchPaths").toObject();
        CHECK(paths.value("windows").toArray().at(0) == "C:\\tools");
        CHECK(paths.value("linux") == input.value("searchPaths").toObject().value("linux"));
        CHECK(paths.value("macos").toArray().at(0) == "/m");
    }
}

TEST_CASE("A search paths value that is not an object is reported and kept on write",
          "[tools][json]") {
    const std::string text = R"({"arraw": "external-tools", "version": 1, "searchPaths": "x"})";
    CollectedDiagnostics log;
    ParsedTools parsed = parse(text, log);
    CHECK(count(log, Notice::SettingMalformed) == 1);
    CHECK(parsed.searchPaths.empty());
    CHECK(objectOf(writeExternalTools(parsed)).value("searchPaths") == "x");

    parsed.searchPaths["linux"] = {"/opt"};
    const QJsonObject replaced = objectOf(writeExternalTools(parsed));
    CHECK(replaced.value("searchPaths").toObject().value("linux").toArray().at(0) == "/opt");
}

TEST_CASE("A tool that is not valid cannot be encoded", "[tools][json]") {
    ExternalTool tool;
    tool.name = "ok";
    tool.resultSuffix = "-x";
    tool.steps = {{{"prog", "{output}"}}};
    CHECK_NOTHROW(toolEntry(tool, nullptr));
    ExternalTool blank = tool;
    blank.name = " ";
    CHECK_THROWS_AS(toolEntry(blank, nullptr), std::invalid_argument);
    ExternalTool noOutput = tool;
    noOutput.steps = {{{"prog"}}};
    CHECK_THROWS_AS(toolEntry(noOutput, nullptr), std::invalid_argument);
    ExternalTool nul = tool;
    nul.steps = {{{"prog", std::string("a\0b", 3), "{output}"}}};
    CHECK_THROWS_AS(toolEntry(nul, nullptr), std::invalid_argument);
}

TEST_CASE("The tools notices have sentences", "[tools][json][diagnostics]") {
    const Diagnostic unusable{.notice = Notice::ExternalToolUnusable,
                              .values = {std::string("Future"), std::string("unknown kind")}};
    CHECK_THAT(describe(unusable), Catch::Matchers::ContainsSubstring("'Future'"));
    CHECK_THAT(describe(unusable), Catch::Matchers::ContainsSubstring("unknown kind"));
    const Diagnostic bad{.notice = Notice::ExternalToolsUnreadable,
                         .values = {std::string("it is not JSON")}};
    CHECK_THAT(describe(bad), Catch::Matchers::ContainsSubstring("it is not JSON"));
}

TEST_CASE("Every stored version of the tools file is still read, and written as the current one",
          "[tools][json][versions]") {
    // Fixtures of a version are frozen: a change that breaks reading one is a breaking change, so
    // the version is raised and a directory for it added (ADR 054), never a fixture edited.
    const fs::path root = test::fixture("config/external-tools");
    REQUIRE(fs::is_directory(root / ("v" + std::to_string(externalToolsVersion))));

    std::size_t files = 0;
    for (const auto& versionDirectory : fs::directory_iterator(root)) {
        const std::string name = versionDirectory.path().filename().string();
        if (!versionDirectory.is_directory() || !name.starts_with('v')) {
            continue;
        }
        REQUIRE(std::stoi(name.substr(1)) <= externalToolsVersion);
        for (const auto& stored : fs::directory_iterator(versionDirectory.path())) {
            if (stored.path().extension() != ".json") {
                continue;
            }
            ++files;
            INFO(stored.path().string());
            const std::string text = slurp(stored.path());
            CollectedDiagnostics log;
            const ParsedTools parsed = parse(text, log);
            CHECK(log.entries().empty());
            CHECK(parsed.state == ExportPresetFileState::Read);
            REQUIRE_FALSE(parsed.entries.empty());
            for (const ToolEntry& entry : parsed.entries) {
                CHECK(entry.tool);
            }

            const std::string rewritten = writeExternalTools(parsed);
            const QJsonObject written = objectOf(rewritten);
            CHECK(written.value("version") == externalToolsVersion);
            CollectedDiagnostics again;
            const ParsedTools reread = parse(rewritten, again);
            CHECK(again.entries().empty());
            REQUIRE(reread.entries.size() == parsed.entries.size());
            for (std::size_t i = 0; i < parsed.entries.size(); ++i) {
                CHECK(reread.entries[i].name == parsed.entries[i].name);
            }
            if (stored.path().filename() == "complete.json") {
                // Every key is there, so nothing is added or lost.
                CHECK(written == objectOf(text));
                CHECK(parsed.entries.size() == 3);
                CHECK(find(parsed, "Custom panorama")->modes.size() == 3);
                CHECK(find(parsed, "Custom panorama")->linearDepth == 16);
            }
            if (stored.path().filename() == "minimal.json") {
                const ExternalTool* tool = find(parsed, "Copy");
                REQUIRE(tool != nullptr);
                CHECK(tool->modes == std::vector<FrameMode>{FrameMode::ApplySettings});
                CHECK(tool->resultExtension == "tif");
                CHECK(tool->linearDepth == 32);
            }
        }
    }
    CHECK(files >= 2);
}
