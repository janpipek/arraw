#include "support/TempDir.h"

#include <ExternalTools.h>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace arraw;
using Strings = std::vector<std::string>;

namespace {

ExternalTool validTool() {
    ExternalTool tool;
    tool.name = "custom";
    tool.resultSuffix = "-custom";
    tool.steps = {ToolStep{{"merge", "{inputs}", "-o", "{output}"}}};
    return tool;
}

bool hasProblem(const ExternalTool& tool) {
    return !validateTool(tool).empty();
}

FileLister listing(Strings names) {
    return [names = std::move(names)](std::string_view pattern) {
        Strings found;
        for (const std::string& name : names) {
            if (patternMatches(pattern, name)) {
                found.push_back(name);
            }
        }
        return found;
    };
}

} // namespace

TEST_CASE("{inputs} expands to one relative name per frame, in order", "[tools]") {
    Placeholders values;
    values.inputs = {"frame-001.tif", "frame-002.tif", "frame-003.tif"};
    const Strings argv =
        expandStep(ToolStep{{"merge", "-v", "{inputs}", "-o", "out"}}, values, listing({}));
    REQUIRE(argv ==
            Strings{"merge", "-v", "frame-001.tif", "frame-002.tif", "frame-003.tif", "-o", "out"});
}

TEST_CASE("A scalar placeholder may sit inside an argument; a list placeholder may not",
          "[tools]") {
    Placeholders values;
    values.inputs = {"frame-001.tif"};
    values.first = "frame-001.tif";
    values.output = "result.tif";
    values.workdir = "/tmp/work";
    const Strings argv = expandStep(
        ToolStep{{"tool", "--out={output}", "{first}", "--dir={workdir}/x"}}, values, listing({}));
    REQUIRE(argv == Strings{"tool", "--out=result.tif", "frame-001.tif", "--dir=/tmp/work/x"});

    const ToolStep joined{{"tool", "--in={inputs}"}};
    REQUIRE_THROWS_AS(expandStep(joined, values, listing({})), std::invalid_argument);
    ExternalTool tool = validTool();
    tool.steps.push_back(joined);
    REQUIRE(hasProblem(tool));
    tool.steps.back() = ToolStep{{"tool", "{files:*.tif}x"}};
    REQUIRE(hasProblem(tool));
}

TEST_CASE("{{ and }} give literal braces; a lone brace is invalid", "[tools]") {
    Placeholders values;
    values.output = "result.tif";
    const Strings argv =
        expandStep(ToolStep{{"tool", "{{{output}}}", "a{{b}}"}}, values, listing({}));
    REQUIRE(argv == Strings{"tool", "{result.tif}", "a{b}"});

    for (const char* bad : {"a{b", "a}b", "{", "}", "{{{"}) {
        CAPTURE(bad);
        ExternalTool tool = validTool();
        tool.steps.push_back(ToolStep{{"tool", bad}});
        REQUIRE(hasProblem(tool));
        REQUIRE_THROWS_AS(expandStep(tool.steps.back(), values, listing({})),
                          std::invalid_argument);
    }
}

TEST_CASE("{files:PATTERN} expands to the matching files, sorted; no match is a failure naming it",
          "[tools]") {
    const FileLister lister = listing({"remapped0002.tif", "project.pto", "remapped0000.tif",
                                       "remapped0001.tif", "remapped.log"});
    const Strings argv =
        expandStep(ToolStep{{"enblend", "{files:remapped*.tif}"}}, Placeholders{}, lister);
    REQUIRE(argv == Strings{"enblend", "remapped0000.tif", "remapped0001.tif", "remapped0002.tif"});

    try {
        (void)expandStep(ToolStep{{"enblend", "{files:aligned_*.tif}"}}, Placeholders{}, lister);
        FAIL("expected a failure");
    } catch (const std::runtime_error& error) {
        REQUIRE(std::string(error.what()).find("aligned_*.tif") != std::string::npos);
    }
}

TEST_CASE("A file pattern matches with * only", "[tools]") {
    REQUIRE(patternMatches("a*.tif", "a.tif"));
    REQUIRE(patternMatches("a*.tif", "abc.tif"));
    REQUIRE(patternMatches("*", ""));
    REQUIRE(patternMatches("a*b*c", "aXbYbZc"));
    REQUIRE_FALSE(patternMatches("a*.tif", "b.tif"));
    REQUIRE_FALSE(patternMatches("a*.tif", "a.tiff"));
    REQUIRE_FALSE(patternMatches("a?c", "abc"));
}

TEST_CASE("An unknown placeholder, a step without a program, or a tool without {output} is invalid",
          "[tools]") {
    REQUIRE_FALSE(hasProblem(validTool()));

    ExternalTool unknown = validTool();
    unknown.steps.push_back(ToolStep{{"tool", "{nope}"}});
    REQUIRE(hasProblem(unknown));

    ExternalTool badFiles = validTool();
    badFiles.steps.push_back(ToolStep{{"tool", "{files:}"}});
    REQUIRE(hasProblem(badFiles));
    badFiles.steps.back() = ToolStep{{"tool", "{files:../*.tif}"}};
    REQUIRE(hasProblem(badFiles));

    ExternalTool noProgram = validTool();
    noProgram.steps.push_back(ToolStep{});
    REQUIRE(hasProblem(noProgram));
    noProgram.steps.back() = ToolStep{{""}};
    REQUIRE(hasProblem(noProgram));

    ExternalTool listProgram = validTool();
    listProgram.steps.push_back(ToolStep{{"{inputs}"}});
    REQUIRE(hasProblem(listProgram));

    ExternalTool placeholderProgram = validTool();
    placeholderProgram.steps.push_back(ToolStep{{"{workdir}/merge.sh"}});
    REQUIRE(hasProblem(placeholderProgram));

    ExternalTool noOutput = validTool();
    noOutput.steps = {ToolStep{{"merge", "{inputs}"}}};
    REQUIRE(hasProblem(noOutput));

    ExternalTool noSteps = validTool();
    noSteps.steps.clear();
    REQUIRE(hasProblem(noSteps));

    ExternalTool noName = validTool();
    noName.name.clear();
    REQUIRE(hasProblem(noName));
}

TEST_CASE("An unsafe suffix, extension or linear depth is invalid", "[tools]") {
    for (const char* suffix : {"", "a/b", "..\\x", "a:b", "a b", "a*"}) {
        CAPTURE(suffix);
        ExternalTool tool = validTool();
        tool.resultSuffix = suffix;
        REQUIRE(hasProblem(tool));
    }
    for (const char* extension : {"", ".tif", "t/f", "ti f"}) {
        CAPTURE(extension);
        ExternalTool tool = validTool();
        tool.resultExtension = extension;
        REQUIRE(hasProblem(tool));
    }
    for (const char* extension : {"xmp", "XMP", "Xmp"}) {
        CAPTURE(extension);
        ExternalTool tool = validTool();
        tool.resultExtension = extension;
        REQUIRE(hasProblem(tool));
    }
    ExternalTool depth = validTool();
    depth.linearDepth = 8;
    REQUIRE(hasProblem(depth));
    depth.linearDepth = 16;
    REQUIRE_FALSE(hasProblem(depth));
}

TEST_CASE("A default mode outside the accepted modes, or an unknown mode, is invalid", "[tools]") {
    ExternalTool outside = validTool();
    outside.modes = {FrameMode::Linear, FrameMode::Original};
    outside.defaultMode = FrameMode::ApplySettings;
    REQUIRE(hasProblem(outside));
    outside.defaultMode = FrameMode::Original;
    REQUIRE_FALSE(hasProblem(outside));

    ExternalTool none = validTool();
    none.modes.clear();
    REQUIRE(hasProblem(none));

    for (const FrameMode mode : {FrameMode::Original, FrameMode::IgnoreSettings,
                                 FrameMode::ApplySettings, FrameMode::Linear}) {
        REQUIRE(parseFrameMode(tokenOf(mode)) == mode);
    }
    REQUIRE(tokenOf(FrameMode::IgnoreSettings) == "ignore-settings");
    REQUIRE_FALSE(parseFrameMode("linear16").has_value());
    REQUIRE_FALSE(parseFrameMode("").has_value());
    REQUIRE_FALSE(parseFrameMode("Linear").has_value());
}

TEST_CASE("Arguments with spaces and non-ASCII characters pass through unchanged, as UTF-8",
          "[tools]") {
    Placeholders values;
    values.inputs = {"frame 001.tif"};
    values.workdir = "/tmp/Fotos \xC3\xBC"
                     "ber/\xE6\x97\xA5\xE6\x9C\xAC";
    const Strings argv =
        expandStep(ToolStep{{"t\xC3\xB6ol", "caf\xC3\xA9 au lait", "{workdir}", "{inputs}"}},
                   values, listing({}));
    REQUIRE(argv == Strings{"t\xC3\xB6ol", "caf\xC3\xA9 au lait", values.workdir, "frame 001.tif"});

    ExternalTool tool = validTool();
    tool.steps.push_back(ToolStep{{"t\xC3\xB6ol", "caf\xC3\xA9"}});
    tool.resultSuffix = "-\xC3\xBC"
                        "ber";
    REQUIRE_FALSE(hasProblem(tool));
}

TEST_CASE("The built-in tools are valid, linear only, and each writes {output}", "[tools]") {
    const auto& tools = builtInExternalTools();
    REQUIRE(tools.size() == 2);
    REQUIRE(tools[0].name == "hugin-panorama");
    REQUIRE(tools[0].resultSuffix == "-pano");
    REQUIRE(tools[1].name == "enfuse-focus-stack");
    REQUIRE(tools[1].resultSuffix == "-stack");
    for (const ExternalTool& tool : tools) {
        CAPTURE(tool.name);
        REQUIRE(validateTool(tool).empty());
        REQUIRE(tool.builtIn);
        REQUIRE(tool.defaultMode == FrameMode::Linear);
        REQUIRE(tool.modes == std::vector<FrameMode>{FrameMode::Linear});
        REQUIRE(tool.linearDepth == 32);
        REQUIRE(minimumFrames(tool.kind) == 2);

        Placeholders values;
        values.inputs = {"frame-001.tif", "frame-002.tif"};
        values.output = resultName(tool, FrameMode::Linear);
        REQUIRE(values.output == "result.tif");
        const FileLister lister = listing(
            {"remapped0000.tif", "remapped0001.tif", "aligned_0000.tif", "aligned_0001.tif"});
        bool wroteOutput = false;
        for (const ToolStep& step : tool.steps) {
            for (const std::string& argument : expandStep(step, values, lister)) {
                wroteOutput = wroteOutput || argument == "result.tif";
            }
        }
        REQUIRE(wroteOutput);
    }
}

TEST_CASE("The built-in presets run the planned commands", "[tools]") {
    const auto& tools = builtInExternalTools();
    REQUIRE(tools.size() == 2);
    const std::vector<Strings> pano{
        {"pto_gen", "-o", "project.pto", "{inputs}"},
        {"cpfind", "--multirow", "-o", "project.pto", "project.pto"},
        {"cpclean", "-o", "project.pto", "project.pto"},
        {"autooptimiser", "-p", "-l", "-s", "-o", "project.pto", "project.pto"},
        {"pano_modify", "--canvas=AUTO", "--crop=AUTO", "-o", "project.pto", "project.pto"},
        {"nona", "-r", "hdr", "-m", "TIFF_m", "-o", "remapped", "project.pto"},
        {"enblend", "--blend-colorspace=identity", "-o", "{output}", "{files:remapped*.tif}"},
    };
    const std::vector<Strings> stack{
        {"align_image_stack", "-l", "-m", "-a", "aligned_", "{inputs}"},
        {"enfuse", "--blend-colorspace=identity", "--exposure-weight=0", "--saturation-weight=0",
         "--contrast-weight=1", "--contrast-edge-scale=0.3", "--hard-mask", "-o", "{output}",
         "{files:aligned_*.tif}"},
    };
    for (const auto& [tool, expected] :
         {std::pair{&tools[0], &pano}, std::pair{&tools[1], &stack}}) {
        CAPTURE(tool->name);
        REQUIRE(tool->steps.size() == expected->size());
        for (std::size_t i = 0; i < expected->size(); ++i) {
            CAPTURE(i);
            REQUIRE(tool->steps[i].argv == (*expected)[i]);
        }
    }
}

TEST_CASE("The result is named after the mode", "[tools]") {
    ExternalTool tool = validTool();
    tool.resultExtension = "png";
    REQUIRE(resultName(tool, FrameMode::Linear) == "result.tif");
    REQUIRE(resultName(tool, FrameMode::ApplySettings) == "result.png");
    REQUIRE(minimumFrames(ExternalToolKind::Custom) == 1);
}

TEST_CASE("An argument with a cmd metacharacter is reported", "[tools]") {
    for (const char* bad :
         {"100%", "a^b", "a&b", "a|b", "a<b", "a>b", "a\"b", "hi!", "a\nb", "a\rb"}) {
        CAPTURE(bad);
        REQUIRE(cmdArgumentProblem(bad).has_value());
    }
    REQUIRE_FALSE(cmdArgumentProblem("frame-001.tif").has_value());
    REQUIRE_FALSE(cmdArgumentProblem("--blend-colorspace=identity").has_value());
    REQUIRE_FALSE(cmdArgumentProblem("caf\xC3\xA9 au lait.tif").has_value());
    const auto problem = cmdArgumentProblem("a&b");
    REQUIRE(problem->find("a&b") != std::string::npos);
}

// POSIX only: it needs executable scripts; on Windows the lookup goes through PATHEXT.
#ifndef _WIN32
TEST_CASE("findPrograms finds a program in a search path before PATH, and reports a missing one",
          "[tools]") {
    const arraw::test::TempDir first;
    const arraw::test::TempDir second;
    for (const auto* folder : {&first, &second}) {
        const auto program = folder->file("arraw-test-tool");
        std::ofstream(program) << "#!/bin/sh\n";
        std::filesystem::permissions(program, std::filesystem::perms::owner_all);
    }
    // A program that exists on PATH as well as in the first folder: the folder wins.
    const auto shadow = first.file("sh");
    std::ofstream(shadow) << "#!/bin/sh\n";
    std::filesystem::permissions(shadow, std::filesystem::perms::owner_all);

    ExternalTool tool = validTool();
    tool.steps = {ToolStep{{"arraw-test-tool", "{output}"}}, ToolStep{{"sh", "-c"}},
                  ToolStep{{"arraw-test-tool"}}, ToolStep{{"arraw-no-such-tool"}}};
    const auto found = findPrograms(tool, {first.path(), second.path()});
    REQUIRE(found.size() == 3);
    REQUIRE(found[0].program == "arraw-test-tool");
    REQUIRE(found[0].found());
    REQUIRE(found[0].path == first.file("arraw-test-tool"));
    REQUIRE(found[1].found());
    REQUIRE(found[1].path == shadow);
    REQUIRE(found[2].program == "arraw-no-such-tool");
    REQUIRE_FALSE(found[2].found());

    const auto swapped = findPrograms(tool, {second.path(), first.path()});
    REQUIRE(swapped[0].path == second.file("arraw-test-tool"));

    const auto viaPath = findPrograms(tool, {});
    REQUIRE(viaPath[1].found());
    REQUIRE(viaPath[1].path != shadow);
    REQUIRE_FALSE(viaPath[0].found());
}

TEST_CASE("findPrograms reports the unescaped program and does not search for a placeholder",
          "[tools]") {
    const arraw::test::TempDir folder;
    const auto program = folder.file("{arraw}tool");
    std::ofstream(program) << "#!/bin/sh\n";
    std::filesystem::permissions(program, std::filesystem::perms::owner_all);

    ExternalTool tool = validTool();
    tool.steps = {ToolStep{{"{{arraw}}tool", "{output}"}}, ToolStep{{"a{b"}},
                  ToolStep{{"{workdir}/x"}}, ToolStep{}, ToolStep{{""}}};
    const auto found = findPrograms(tool, {folder.path()});
    REQUIRE(found.size() == 3);
    REQUIRE(found[0].found());
    REQUIRE(found[0].path == program);
    REQUIRE(found[0].program == expandStep(tool.steps[0], Placeholders{}, listing({})).front());
    REQUIRE(found[1].program == "a{b");
    REQUIRE_FALSE(found[1].found());
    REQUIRE(found[2].program == "{workdir}/x");
    REQUIRE_FALSE(found[2].found());
}
#endif

TEST_CASE("A tool name must be one a preset name could be", "[tools][validate]") {
    ExternalTool tool = validTool();
    REQUIRE(validateTool(tool).empty());
    SECTION("an empty name has no name") {
        tool.name.clear();
        const auto problems = validateTool(tool);
        REQUIRE(problems.size() == 1);
        CHECK(problems.front() == "The tool has no name.");
    }
    SECTION("a blank name") {
        tool.name = "  \t ";
        CHECK(validateTool(tool).size() == 1);
    }
    SECTION("a control character") {
        tool.name = "a\x07"
                    "b";
        CHECK(validateTool(tool).size() == 1);
    }
    SECTION("64 characters are valid, 65 are not") {
        tool.name = std::string(64, 'x');
        CHECK(validateTool(tool).empty());
        tool.name = std::string(65, 'x');
        CHECK(validateTool(tool).size() == 1);
    }
}

TEST_CASE("An argument that holds a NUL character is a problem", "[tools][validate]") {
    ExternalTool tool = validTool();
    tool.steps[0].argv.push_back(std::string("se\0cret", 7));
    const auto problems = validateTool(tool);
    REQUIRE(problems.size() == 1);
    CHECK(problems.front() == "Step 1: an argument holds a NUL character.");
}

TEST_CASE("The built-in tools are valid", "[tools][validate]") {
    for (const ExternalTool& tool : builtInExternalTools()) {
        CHECK(validateTool(tool).empty());
    }
}
