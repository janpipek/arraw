#include "support/TempDir.h"
#include "ui/ExternalToolsDialog.h"

#include <ExternalTools.h>

#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTest>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>

using namespace arraw;
using namespace arraw::app;

// The custom-tool dialog, working on a store in a temporary directory.

namespace {

template <typename T> T& child(const ExternalToolsDialog& dialog, const char* name) {
    auto* widget = dialog.findChild<T*>(name);
    REQUIRE(widget != nullptr);
    return *widget;
}

/// Selects the list row whose text starts with a name.
void select(const ExternalToolsDialog& dialog, const QString& name) {
    auto& list = child<QListWidget>(dialog, "toolList");
    for (int row = 0; row < list.count(); ++row) {
        if (list.item(row)->text().startsWith(name)) {
            list.setCurrentRow(row);
            return;
        }
    }
    FAIL("no such tool in the list: " << name.toStdString());
}

/// A program that certainly exists: the fake tool the tests build.
std::string existingProgram() {
    return ARRAW_FAKE_TOOL;
}

void fillSteps(const ExternalToolsDialog& dialog) {
    child<QPlainTextEdit>(dialog, "toolStepsEdit")
        .setPlainText(QString::fromStdString(existingProgram()) +
                      QStringLiteral("\n--out\n{output}\n{inputs}"));
}

void fillValid(const ExternalToolsDialog& dialog, const QString& name) {
    child<QLineEdit>(dialog, "toolNameEdit").setText(name);
    fillSteps(dialog);
    child<QLineEdit>(dialog, "toolSuffixEdit").setText("-x");
    child<QCheckBox>(dialog, "toolMode_apply-settings").setChecked(true);
}

std::string slurp(const ExternalToolStore& store) {
    std::ifstream in(store.file(), std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

bool hasTool(const ExternalToolStore& store, const std::string& name) {
    return std::ranges::any_of(store.read().tools,
                               [&](const ExternalTool& tool) { return tool.name == name; });
}

} // namespace

#ifndef ARRAW_FAKE_TOOL
#error "ARRAW_FAKE_TOOL must name the arraw-fake-tool executable; see tests/CMakeLists.txt"
#endif

TEST_CASE("Built-ins are listed and cannot be edited or removed", "[app][tools][dialog]") {
    const test::TempDir directory;
    const ExternalToolsDialog dialog{ExternalToolStore(directory.path())};
    auto& list = child<QListWidget>(dialog, "toolList");
    REQUIRE(list.count() == static_cast<int>(builtInExternalTools().size()));
    for (int row = 0; row < list.count(); ++row) {
        list.setCurrentRow(row);
        CHECK(list.item(row)->text().contains("built-in"));
        CHECK(child<QLineEdit>(dialog, "toolNameEdit").isReadOnly());
        CHECK(child<QPlainTextEdit>(dialog, "toolStepsEdit").isReadOnly());
        CHECK_FALSE(child<QPushButton>(dialog, "toolSaveButton").isEnabled());
        CHECK_FALSE(child<QPushButton>(dialog, "toolRemoveButton").isEnabled());
        CHECK(child<QPushButton>(dialog, "toolDuplicateButton").isEnabled());
    }
}

TEST_CASE("A new tool is saved and appears in Merge", "[app][tools][dialog]") {
    const test::TempDir directory;
    const ExternalToolStore store(directory.path());
    ExternalToolsDialog dialog{ExternalToolStore(directory.path())};

    child<QPushButton>(dialog, "toolAddButton").click();
    fillValid(dialog, "My merge");
    auto& save = child<QPushButton>(dialog, "toolSaveButton");
    REQUIRE(save.isEnabled());
    save.click();

    // The Merge menu lists what the catalog does.
    const ExternalToolCatalog catalog = store.read();
    const auto it = std::ranges::find(catalog.tools, "My merge", &ExternalTool::name);
    REQUIRE(it != catalog.tools.end());
    CHECK_FALSE(it->builtIn);
    CHECK(it->resultSuffix == "-x");
    REQUIRE(it->steps.size() == 1);
    CHECK(it->steps[0].argv.size() == 4);

    // The saved tool is selected, editable, and removable.
    CHECK_FALSE(child<QLineEdit>(dialog, "toolNameEdit").isReadOnly());
    child<QPushButton>(dialog, "toolRemoveButton").click();
    CHECK(std::ranges::none_of(store.read().tools,
                               [](const ExternalTool& tool) { return tool.name == "My merge"; }));
}

TEST_CASE("Renaming a saved tool leaves one tool", "[app][tools][dialog]") {
    const test::TempDir directory;
    const ExternalToolStore store(directory.path());
    ExternalToolsDialog dialog{ExternalToolStore(directory.path())};
    child<QPushButton>(dialog, "toolAddButton").click();
    fillValid(dialog, "First");
    child<QPushButton>(dialog, "toolSaveButton").click();
    child<QLineEdit>(dialog, "toolNameEdit").setText("Second");
    child<QPushButton>(dialog, "toolSaveButton").click();

    const ExternalToolCatalog catalog = store.read();
    CHECK(catalog.tools.size() == builtInExternalTools().size() + 1);
    CHECK(std::ranges::any_of(catalog.tools,
                              [](const ExternalTool& tool) { return tool.name == "Second"; }));
}

TEST_CASE("An invalid template shows the reason and cannot be saved", "[app][tools][dialog]") {
    const test::TempDir directory;
    const ExternalToolStore store(directory.path());
    ExternalToolsDialog dialog{ExternalToolStore(directory.path())};
    child<QPushButton>(dialog, "toolAddButton").click();
    fillValid(dialog, "Broken");
    child<QPlainTextEdit>(dialog, "toolStepsEdit").setPlainText("{inputs}\n{nonsense}");

    CHECK_FALSE(child<QPushButton>(dialog, "toolSaveButton").isEnabled());
    CHECK_FALSE(child<QLabel>(dialog, "toolProblems").text().isEmpty());
    child<QPushButton>(dialog, "toolSaveButton").click();
    CHECK(std::ranges::none_of(store.read().tools,
                               [](const ExternalTool& tool) { return tool.name == "Broken"; }));

    // A blank name is refused as well.
    fillValid(dialog, "");
    CHECK_FALSE(child<QPushButton>(dialog, "toolSaveButton").isEnabled());
}

TEST_CASE("Duplicating a built-in makes an editable copy", "[app][tools][dialog]") {
    const test::TempDir directory;
    const ExternalToolStore store(directory.path());
    ExternalToolsDialog dialog{ExternalToolStore(directory.path())};
    const ExternalTool& source = builtInExternalTools().front();
    select(dialog, QString::fromStdString(source.name));
    child<QPushButton>(dialog, "toolDuplicateButton").click();

    CHECK_FALSE(child<QLineEdit>(dialog, "toolNameEdit").isReadOnly());
    CHECK(child<QLineEdit>(dialog, "toolNameEdit").text().contains("copy"));
    auto& save = child<QPushButton>(dialog, "toolSaveButton");
    // The copy is valid as it stands, apart from the missing programs.
    REQUIRE(save.isEnabled());
    save.click();

    const ExternalToolCatalog catalog = store.read();
    REQUIRE(catalog.tools.size() == builtInExternalTools().size() + 1);
    const ExternalTool& copy = catalog.tools.back();
    CHECK_FALSE(copy.builtIn);
    CHECK(copy.steps.size() == source.steps.size());
    CHECK(copy.steps[0].argv == source.steps[0].argv);
    CHECK(copy.kind == source.kind);
}

TEST_CASE("A missing program is marked", "[app][tools][dialog]") {
    const test::TempDir directory;
    ExternalToolsDialog dialog{ExternalToolStore(directory.path())};
    child<QPushButton>(dialog, "toolAddButton").click();
    fillValid(dialog, "Missing");
    auto& programs = child<QLabel>(dialog, "toolPrograms");
    CHECK_FALSE(programs.text().contains("not found"));

    child<QPlainTextEdit>(dialog, "toolStepsEdit")
        .setPlainText("arraw-no-such-program-xyz\n{output}\n{inputs}");
    CHECK(programs.text().contains("arraw-no-such-program-xyz: not found"));
    // A missing program does not stop the tool from being saved.
    CHECK(child<QPushButton>(dialog, "toolSaveButton").isEnabled());
}

TEST_CASE("Steps round-trip through their text", "[app][tools][dialog]") {
    const std::vector<ToolStep> steps = {{{"a", "-x", "{inputs}"}}, {{"b", "{output}"}}};
    const QString text = ExternalToolsDialog::textOfSteps(steps);
    const auto back = ExternalToolsDialog::stepsOfText(text);
    REQUIRE(back.size() == 2);
    CHECK(back[0].argv == steps[0].argv);
    CHECK(back[1].argv == steps[1].argv);
}

TEST_CASE("A name that another tool has is refused", "[app][tools][dialog]") {
    const test::TempDir directory;
    const ExternalToolStore store(directory.path());
    ExternalToolsDialog dialog{ExternalToolStore(directory.path())};
    auto& save = child<QPushButton>(dialog, "toolSaveButton");
    auto& name = child<QLineEdit>(dialog, "toolNameEdit");
    for (const char* each : {"A", "B"}) {
        child<QPushButton>(dialog, "toolAddButton").click();
        fillValid(dialog, each);
        save.click();
    }
    const std::string before = slurp(store);

    // A new tool under the name of a custom tool, in another case, or of a built-in.
    for (const char* taken : {"a", "B", "Hugin-Panorama"}) {
        child<QPushButton>(dialog, "toolAddButton").click();
        fillValid(dialog, taken);
        CHECK_FALSE(save.isEnabled());
        CHECK(child<QLabel>(dialog, "toolProblems").text().contains("already exists"));
        save.click();
    }

    // Renaming A to B's name.
    select(dialog, "A");
    name.setText("b");
    CHECK_FALSE(save.isEnabled());
    save.click();
    // Changing only the case of its own name is fine.
    name.setText("a");
    CHECK(save.isEnabled());

    CHECK(slurp(store) == before);
}

TEST_CASE("Add and Duplicate propose a free name", "[app][tools][dialog]") {
    const test::TempDir directory;
    const ExternalToolStore store(directory.path());
    ExternalToolsDialog dialog{ExternalToolStore(directory.path())};
    auto& name = child<QLineEdit>(dialog, "toolNameEdit");
    auto& add = child<QPushButton>(dialog, "toolAddButton");
    auto& save = child<QPushButton>(dialog, "toolSaveButton");

    add.click();
    const QString first = name.text();
    fillSteps(dialog);
    save.click();
    add.click();
    const QString second = name.text();
    CHECK(first != second);
    CHECK(second == first + " 2");
    fillSteps(dialog);
    save.click();

    child<QPushButton>(dialog, "toolDuplicateButton").click();
    const QString copy = name.text();
    CHECK(copy == second + " copy");
    save.click();
    select(dialog, second);
    child<QPushButton>(dialog, "toolDuplicateButton").click();
    CHECK(name.text() == copy + " 2");
    CHECK(hasTool(store, copy.toStdString()));
}

TEST_CASE("Renaming keeps one tool and its unknown keys", "[app][tools][dialog]") {
    const test::TempDir directory;
    const ExternalToolStore store(directory.path());
    {
        std::ofstream(store.file(), std::ios::binary)
            << R"({"arraw": "external-tools", "version": 1, "tools": [
                {"name": "Mine", "suffix": "-m", "steps": [["p", "{output}"]], "note": "yes"}]})";
    }
    ExternalToolsDialog dialog{ExternalToolStore(directory.path())};
    select(dialog, "Mine");
    child<QLineEdit>(dialog, "toolNameEdit").setText("Yours");
    child<QPushButton>(dialog, "toolSaveButton").click();

    CHECK_FALSE(hasTool(store, "Mine"));
    CHECK(hasTool(store, "Yours"));
    CHECK(store.read().tools.size() == builtInExternalTools().size() + 1);
    const std::string text = slurp(store);
    CHECK(text.find("\"note\"") != std::string::npos);
}

TEST_CASE("Return in a field saves and does not replace the edits", "[app][tools][dialog]") {
    const test::TempDir directory;
    const ExternalToolStore store(directory.path());
    ExternalToolsDialog dialog{ExternalToolStore(directory.path())};
    dialog.show();
    auto& name = child<QLineEdit>(dialog, "toolNameEdit");
    child<QPushButton>(dialog, "toolAddButton").click();
    fillValid(dialog, "Typed");

    QTest::keyClick(&name, Qt::Key_Return);
    CHECK(hasTool(store, "Typed"));
    CHECK(name.text() == "Typed");
    CHECK(child<QPlainTextEdit>(dialog, "toolStepsEdit").toPlainText().contains("{output}"));
    CHECK(child<QListWidget>(dialog, "toolList").currentItem()->text() == "Typed");

    // An invalid draft keeps its edits: Return neither saves nor starts another draft.
    child<QPushButton>(dialog, "toolAddButton").click();
    name.setText("Invalid");
    QTest::keyClick(&name, Qt::Key_Return);
    CHECK(name.text() == "Invalid");
    CHECK_FALSE(hasTool(store, "Invalid"));
    CHECK(dialog.isVisible());
}

TEST_CASE("A fresh draft proposes a suffix and is valid once it has steps",
          "[app][tools][dialog]") {
    const test::TempDir directory;
    ExternalToolsDialog dialog{ExternalToolStore(directory.path())};
    child<QPushButton>(dialog, "toolAddButton").click();
    fillSteps(dialog);
    CHECK(child<QLineEdit>(dialog, "toolSuffixEdit").text() == "-new-tool");
    CHECK(child<QLabel>(dialog, "toolProblems").text().isEmpty());
    CHECK(child<QPushButton>(dialog, "toolSaveButton").isEnabled());

    // The suffix follows the name until the user edits it.
    child<QLineEdit>(dialog, "toolNameEdit").setText("Sky Stack 2");
    CHECK(child<QLineEdit>(dialog, "toolSuffixEdit").text() == "-sky-stack-2");
    child<QLineEdit>(dialog, "toolSuffixEdit").setText("-mine");
    QTest::keyClicks(&child<QLineEdit>(dialog, "toolSuffixEdit"), "x");
    child<QLineEdit>(dialog, "toolNameEdit").setText("Other");
    CHECK(child<QLineEdit>(dialog, "toolSuffixEdit").text() == "-minex");
}

TEST_CASE("Tools the editor cannot write back are read-only and left untouched",
          "[app][tools][dialog]") {
    for (const char* steps : {R"([["p", "", "{output}"]])", R"([["p", "a\nb", "{output}"]])",
                              R"([["p", "  ", "{output}"]])"}) {
        const test::TempDir directory;
        const ExternalToolStore store(directory.path());
        {
            std::ofstream(store.file(), std::ios::binary)
                << R"({"arraw": "external-tools", "version": 1, "tools": [
                    {"name": "Odd", "suffix": "-o", "steps": )"
                << steps << "}]}";
        }
        const std::string before = slurp(store);
        {
            ExternalToolsDialog dialog{ExternalToolStore(directory.path())};
            select(dialog, "Odd");
            CHECK(child<QLineEdit>(dialog, "toolNameEdit").isReadOnly());
            CHECK(child<QPlainTextEdit>(dialog, "toolStepsEdit").isReadOnly());
            CHECK(child<QLineEdit>(dialog, "toolSuffixEdit").isReadOnly());
            CHECK_FALSE(child<QPushButton>(dialog, "toolSaveButton").isEnabled());
            CHECK_FALSE(child<QPushButton>(dialog, "toolDuplicateButton").isEnabled());
            CHECK(child<QLabel>(dialog, "toolProblems").text().contains("line break"));
        }
        CHECK(slurp(store) == before);
    }
}

TEST_CASE("After a save the trimmed name is selected", "[app][tools][dialog]") {
    const test::TempDir directory;
    const ExternalToolStore store(directory.path());
    ExternalToolsDialog dialog{ExternalToolStore(directory.path())};
    child<QPushButton>(dialog, "toolAddButton").click();
    fillValid(dialog, " Foo ");
    child<QPushButton>(dialog, "toolSaveButton").click();

    auto& list = child<QListWidget>(dialog, "toolList");
    REQUIRE(list.currentItem() != nullptr);
    CHECK(list.currentItem()->text() == "Foo");
    CHECK(child<QLineEdit>(dialog, "toolNameEdit").text() == "Foo");
}
