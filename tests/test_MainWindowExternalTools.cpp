#include "DebugLog.h"
#include "support/TempDir.h"
#include "ui/ExternalToolRunDialog.h"
#include "ui/FilmStrip.h"
#include "ui/MainWindow.h"
#include "ui/PhotoView.h"
#include "ui/SettingSlider.h"
#include "ui/StatusLine.h"

#include <ConfigDirectory.h>
#include <ExternalTools.h>
#include <Photo.h>
#include <Sidecar.h>

#include <QAction>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QItemSelectionModel>
#include <QLabel>
#include <QListView>
#include <QMenu>
#include <QSettings>
#include <QStringList>
#include <QTest>
#include <QToolButton>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <vector>

#ifndef ARRAW_FAKE_TOOL
#error "ARRAW_FAKE_TOOL must name the arraw-fake-tool executable; see tests/CMakeLists.txt"
#endif

using namespace arraw;
using namespace arraw::app;

/// Merging shots from the menus, with the questions answered by the test.

namespace {

namespace fs = std::filesystem;

/// Points the configuration directory at a directory for as long as it lives.
class ConfigScope {
public:
    explicit ConfigScope(const fs::path& directory)
        : previous_(qgetenv(configDirectoryVariable)),
          wasSet_(qEnvironmentVariableIsSet(configDirectoryVariable)) {
        qputenv(configDirectoryVariable, QString::fromStdU16String(directory.u16string()).toUtf8());
    }
    ~ConfigScope() {
        if (wasSet_) {
            qputenv(configDirectoryVariable, previous_);
        } else {
            qunsetenv(configDirectoryVariable);
        }
    }
    ConfigScope(const ConfigScope&) = delete;
    ConfigScope& operator=(const ConfigScope&) = delete;

private:
    QByteArray previous_;
    bool wasSet_;
};

/// A custom tool whose one step runs the fake tool; the modes are those of a merge of pictures.
ExternalTool fakeTool(const std::string& name, const std::string& suffix,
                      std::vector<std::string> step) {
    step.insert(step.begin(), ARRAW_FAKE_TOOL);
    ExternalTool tool;
    tool.name = name;
    tool.kind = ExternalToolKind::Custom;
    tool.steps = {ToolStep{std::move(step)}};
    tool.resultSuffix = suffix;
    tool.resultExtension = "tif";
    tool.defaultMode = FrameMode::ApplySettings;
    tool.modes = {FrameMode::Original, FrameMode::IgnoreSettings, FrameMode::ApplySettings};
    return tool;
}

/// Gives a tool a last step that writes its result, as every tool has.
ExternalTool withMerge(ExternalTool tool) {
    tool.steps.push_back(ToolStep{{ARRAW_FAKE_TOOL, "merge", "{output}", "{first}"}});
    return tool;
}

/// A window over three shots of a folder, the first open, with tools of a configuration
/// directory of the test's and the merge's questions answered by the fields below.
struct Window {
    test::TempDir config;
    ConfigScope scope{config.path()};
    test::TempDir folder;
    test::TempDir work;
    DebugLog debugLog;
    MainWindow window{debugLog};

    /// What the mode question was asked with.
    struct Asked {
        std::string tool;
        QStringList names;
        std::size_t reference = 0;
    };

    std::optional<Asked> asked;                           ///< Last question.
    std::optional<MainWindow::ExternalToolChoice> answer; ///< What the dialog "gives".
    std::optional<QString> refused;                       ///< Text of the refusal shown.
    std::optional<QString> failedText;                    ///< Text of the failure shown.
    fs::path failedLog;                                   ///< Log the failure offered.
    std::optional<QString> noticeText;                    ///< Text of the notices shown.
    int chooseCalls = 0;                                  ///< Times the question was asked.

    Window() {
        QSettings().remove("export");
        ExternalToolStore store(config.path());
        store.save(fakeTool("Fake merge", "-merged", {"merge", "{output}", "{first}"}));
        ExternalTool single = fakeTool("Single", "-single", {"merge", "{output}", "{first}"});
        single.modes = {FrameMode::Original};
        single.defaultMode = FrameMode::Original;
        store.save(single);
        ExternalTool pair = fakeTool("Pair", "-pair", {"merge", "{output}", "{first}"});
        pair.kind = ExternalToolKind::Panorama;
        store.save(pair);
        ExternalTool missing = fakeTool("Missing", "-missing", {"merge", "{output}", "{first}"});
        missing.steps.front().argv.front() = "arraw-no-such-program";
        store.save(missing);
        store.save(withMerge(fakeTool("Failing", "-failing", {"fail", "3"})));
        store.save(withMerge(fakeTool("Slow", "-slow", {"sleep", "30"})));

        const fs::path fixtures(ARRAW_TEST_DATA_DIR);
        addShot(fixtures / "preview-32x24.dng", "a.dng", 0.5F);
        addShot(fixtures / "bayer-32x24.dng", "b.dng", 1.0F);
        addShot(fixtures / "bayer-32x24.dng", "c.dng", 1.5F);
        window.setExternalToolPrompts(
            {.choose =
                 [this](const ExternalTool& tool, const QStringList& names,
                        std::size_t reference) -> std::optional<MainWindow::ExternalToolChoice> {
                 ++chooseCalls;
                 asked = Asked{tool.name, names, reference};
                 return answer;
             },
             .refused = [this](const QString& text) { refused = text; },
             .failed =
                 [this](const QString& text, const fs::path& log) {
                     failedText = text;
                     failedLog = log;
                 },
             .notices = [this](const QString& text) { noticeText = text; }});
        window.openInitialPath(folder.file("a.dng"));
        window.show();
        REQUIRE(QTest::qWaitForWindowExposed(&window));
        REQUIRE(QTest::qWaitFor([this] { return !view().wholeFrameImage().isNull(); }, 20000));
    }

    void addShot(const fs::path& from, const char* name, float exposure) const {
        const fs::path path = folder.file(name);
        fs::copy_file(from, path);
        const Photo bare = openPhoto(path);
        DevelopState state = bare.state();
        state.settings.tone.exposure = exposure;
        writeSidecar(Photo(path, bare.metadata(), state));
    }

    [[nodiscard]] PhotoView& view() const {
        return *window.findChild<PhotoView*>();
    }

    [[nodiscard]] StatusLine& status() const {
        return *window.findChild<StatusLine*>();
    }

    [[nodiscard]] FilmStrip& strip() const {
        return *window.findChild<FilmStrip*>();
    }

    [[nodiscard]] QString path(const char* name) const {
        return QString::fromStdU16String(folder.file(name).u16string());
    }

    /// The File > Merge menu, filled as it is when it opens.
    [[nodiscard]] QMenu& mergeMenu() const {
        auto* menu = window.findChild<QMenu*>("mergeMenu");
        REQUIRE(menu != nullptr);
        emit menu->aboutToShow();
        return *menu;
    }

    [[nodiscard]] static QAction* find(const QMenu& menu, const QString& text) {
        const auto actions = menu.actions();
        const auto it = std::ranges::find(actions, text, &QAction::text);
        return it == actions.end() ? nullptr : *it;
    }

    /// Selects the shots of the strip's first rows, the open one included.
    void select(int rows) {
        auto* list = strip().findChild<QListView*>();
        REQUIRE(list != nullptr);
        list->selectionModel()->clearSelection();
        for (int row = 0; row < rows; ++row) {
            list->selectionModel()->select(list->model()->index(row, 0),
                                           QItemSelectionModel::Select);
        }
    }

    /// Waits until no merge is on the status line and the run is over.
    [[nodiscard]] bool waitForEnd() const {
        return QTest::qWaitFor(
            [this] {
                return !status().cancelButton()->isVisible() && !status().message().contains("…");
            },
            60000);
    }

    [[nodiscard]] std::vector<std::string> folderNames() const {
        std::vector<std::string> names;
        for (const auto& entry : fs::directory_iterator(folder.path())) {
            names.push_back(entry.path().filename().string());
        }
        std::ranges::sort(names);
        return names;
    }
};

} // namespace

TEST_CASE("Merge lists the tools, the built-ins first", "[app][window][tools]") {
    Window w;
    const QMenu& menu = w.mergeMenu();
    QStringList texts;
    for (const QAction* action : menu.actions()) {
        if (!action->isSeparator()) {
            texts << action->text();
        }
    }
    const auto builtIns = builtInExternalTools();
    REQUIRE(texts.size() >= static_cast<qsizetype>(builtIns.size()) + 6);
    for (std::size_t i = 0; i < builtIns.size(); ++i) {
        CHECK(texts[static_cast<qsizetype>(i)].toStdString() == builtIns[i].name);
    }
    // The file's tools follow, by name, and the file's own editor is the last item.
    CHECK(texts.contains("Fake merge"));
    CHECK(texts.contains("Slow"));
    CHECK(texts.last() == "Edit Tools File…");
    CHECK(texts.indexOf("Fake merge") >= static_cast<qsizetype>(builtIns.size()));
}

TEST_CASE("Merge is disabled for one shot, and a tool with missing programs is disabled "
          "with the reason",
          "[app][window][tools]") {
    Window w;
    w.select(1);
    const QMenu& menu = w.mergeMenu();
    const QAction* pair = Window::find(menu, "Pair");
    REQUIRE(pair != nullptr);
    CHECK_FALSE(pair->isEnabled());
    CHECK(pair->toolTip().contains("at least 2"));

    const QAction* missing = Window::find(menu, "Missing");
    REQUIRE(missing != nullptr);
    CHECK_FALSE(missing->isEnabled());
    CHECK(missing->toolTip().contains("arraw-no-such-program"));

    // A tool that needs one shot is usable with one.
    const QAction* fake = Window::find(menu, "Fake merge");
    REQUIRE(fake != nullptr);
    CHECK(fake->isEnabled());

    // Two shots satisfy the pair tool.
    w.select(2);
    CHECK(Window::find(w.mergeMenu(), "Pair")->isEnabled());
}

TEST_CASE("A tool with several modes asks for one, its default selected", "[app][window][tools]") {
    Window w;
    w.answer = std::nullopt; // Cancelled.
    w.window.runExternalTool(fakeTool("Fake merge", "-merged", {"merge", "{output}", "{first}"}),
                             {w.path("a.dng"), w.path("b.dng")}, {}, w.work.path());
    REQUIRE(w.asked.has_value());
    CHECK(w.asked->tool == "Fake merge");
    CHECK(w.asked->names == QStringList{"a.dng", "b.dng"});
    CHECK(w.asked->reference == 0);
    CHECK(w.chooseCalls == 1);
    // Cancelled: nothing runs, nothing is written.
    CHECK(w.status().message().isEmpty());
    CHECK(w.folderNames().size() == 6); // Three shots and their sidecars.

    // A tool that accepts one mode runs without asking.
    ExternalTool single = fakeTool("Single", "-single", {"merge", "{output}", "{first}"});
    single.modes = {FrameMode::Original};
    single.defaultMode = FrameMode::Original;
    w.window.runExternalTool(single, {w.path("a.dng"), w.path("b.dng")}, {}, w.work.path());
    CHECK(w.chooseCalls == 1);
    CHECK(QTest::qWaitFor([&] { return fs::exists(w.folder.file("a-single.tif")); }, 60000));

    // The real dialog: the default is selected, and each mode says what it means.
    ExternalTool tool = fakeTool("Fake merge", "-merged", {"merge"});
    ExternalToolRunDialog dialog(tool, {"a.dng", "b.dng"}, 1);
    CHECK(dialog.mode() == FrameMode::ApplySettings);
    CHECK(dialog.reference() == 1);
    auto* modes = dialog.findChild<QComboBox*>("toolModeCombo");
    REQUIRE(modes != nullptr);
    CHECK(modes->count() == 3);
    const auto* description = dialog.findChild<QLabel*>("toolModeDescription");
    REQUIRE(description != nullptr);
    CHECK(description->text() == ExternalToolRunDialog::descriptionOf(FrameMode::ApplySettings));
    modes->setCurrentIndex(0);
    CHECK(dialog.mode() == FrameMode::Original);
    CHECK(description->text() == ExternalToolRunDialog::descriptionOf(FrameMode::Original));
    CHECK_FALSE(description->text().isEmpty());
}

TEST_CASE("Merging selected shots writes the result beside the first and selects it",
          "[app][window][tools]") {
    Window w;
    w.answer = MainWindow::ExternalToolChoice{FrameMode::Original, 0};
    w.select(2);
    QAction* action = Window::find(w.mergeMenu(), "Fake merge");
    REQUIRE(action != nullptr);
    REQUIRE(action->isEnabled());
    // The window's work folder is the system's; the result lands beside the first shot.
    action->trigger();
    const fs::path result = w.folder.file("a-merged.tif");
    REQUIRE(QTest::qWaitFor([&] { return w.strip().targets() == std::vector{result}; }, 60000));
    REQUIRE(w.waitForEnd());
    CHECK(fs::exists(result));
    CHECK(fs::exists(sidecarPath(result)));
    CHECK(w.status().message().startsWith("Merged"));
    // The open photograph stays, with no question about it.
    CHECK(w.strip().activePrimary() == w.folder.file("a.dng"));
}

TEST_CASE("The open shot is the reference when it is selected, and goes with its unsaved edits",
          "[app][window][tools]") {
    Window w;
    const ExternalTool tool = fakeTool("Fake merge", "-merged", {"merge", "{output}", "{first}"});
    // The open shot, a.dng, is second in the list: it is the reference.
    w.answer = MainWindow::ExternalToolChoice{FrameMode::ApplySettings, 1};
    w.window.runExternalTool(tool, {w.path("b.dng"), w.path("a.dng")}, {}, w.work.path());
    REQUIRE(w.asked.has_value());
    CHECK(w.asked->reference == 1);
    REQUIRE(QTest::qWaitFor([&] { return fs::exists(w.folder.file("b-merged.tif")); }, 60000));
    REQUIRE(w.waitForEnd());

    // Not among them: the first is the reference.
    w.window.runExternalTool(tool, {w.path("b.dng"), w.path("c.dng")}, {}, w.work.path());
    CHECK(w.asked->reference == 0);
    REQUIRE(w.waitForEnd());

    // An edit of the open shot that is not saved: a merge of the shot in a mode that applies
    // settings differs from the one without the edit, and one of the original does not.
    const auto merge = [&](FrameMode mode) {
        const auto before = w.folderNames();
        w.answer = MainWindow::ExternalToolChoice{mode, 0};
        w.window.runExternalTool(tool, {w.path("a.dng"), w.path("b.dng")}, {}, w.work.path());
        REQUIRE(QTest::qWaitFor([&] { return w.folderNames().size() > before.size() + 1; }, 60000));
        REQUIRE(w.waitForEnd());
        std::vector<std::string> added;
        std::ranges::set_difference(w.folderNames(), before, std::back_inserter(added));
        const auto it = std::ranges::find_if(
            added, [](const std::string& name) { return name.ends_with(".tif"); });
        REQUIRE(it != added.end());
        std::ifstream in(w.folder.file(it->c_str()), std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const std::string saved = merge(FrameMode::ApplySettings);
    const std::string savedOriginal = merge(FrameMode::Original);
    for (auto* row : w.window.findChildren<SettingSlider*>()) {
        if (row->key() == "exposure") {
            row->findChild<QDoubleSpinBox*>()->setValue(3.0);
        }
    }
    CHECK(merge(FrameMode::ApplySettings) != saved);
    CHECK(merge(FrameMode::Original) == savedOriginal);
}

TEST_CASE("A preflight failure lists the frames", "[app][window][tools]") {
    Window w;
    // A sidecar that cannot be read would lose its shot's edits, so the run is refused.
    {
        std::ofstream broken(sidecarPath(w.folder.file("b.dng")), std::ios::binary);
        broken << "{ not a sidecar";
    }
    w.answer = MainWindow::ExternalToolChoice{FrameMode::ApplySettings, 0};
    const ExternalTool tool = fakeTool("Fake merge", "-merged", {"merge", "{output}", "{first}"});
    w.window.runExternalTool(tool, {w.path("a.dng"), w.path("b.dng")}, {}, w.work.path());
    REQUIRE(QTest::qWaitFor([&] { return w.refused.has_value(); }, 60000));
    CHECK(w.refused->contains("b.dng"));
    CHECK(w.refused->contains("Fake merge"));
    CHECK(w.refused->contains("its settings file cannot be read"));
    CHECK_FALSE(fs::exists(w.folder.file("a-merged.tif")));
    CHECK_FALSE(w.failedText.has_value());
}

TEST_CASE("A failing tool shows the step and offers the log", "[app][window][tools]") {
    Window w;
    w.answer = MainWindow::ExternalToolChoice{FrameMode::Original, 0};
    const ExternalTool tool = withMerge(fakeTool("Failing", "-failing", {"fail", "3"}));
    w.window.runExternalTool(tool, {w.path("a.dng"), w.path("b.dng")}, {}, w.work.path());
    REQUIRE(QTest::qWaitFor([&] { return w.failedText.has_value(); }, 60000));
    CHECK(w.failedText->contains("Failing"));
    CHECK(w.failedText->contains("step 1"));
    CHECK_FALSE(w.failedLog.empty());
    CHECK(fs::exists(w.failedLog));
    CHECK(w.failedLog.filename() == "tool.log");
    CHECK_FALSE(w.refused.has_value());
    CHECK_FALSE(fs::exists(w.folder.file("a-failing.tif")));
    CHECK(w.status().message() == "Merge failed.");
}

TEST_CASE("Cancel stops the run and leaves no result", "[app][window][tools]") {
    Window w;
    w.answer = MainWindow::ExternalToolChoice{FrameMode::Original, 0};
    const ExternalTool slow = withMerge(fakeTool("Slow", "-slow", {"sleep", "30"}));
    w.window.runExternalTool(slow, {w.path("a.dng"), w.path("b.dng")}, {}, w.work.path());
    QToolButton* cancel = w.status().cancelButton();
    REQUIRE(QTest::qWaitFor(
        [&] { return w.status().message().contains("running") && cancel->isVisible(); }, 60000));
    CHECK(w.status().message().startsWith("Merging 2 shots with Slow: running"));
    CHECK(w.status().message().contains("(1 of 2)"));
    cancel->click();
    REQUIRE(QTest::qWaitFor([&] { return w.status().message() == "Merge cancelled."; }, 60000));
    CHECK_FALSE(cancel->isVisible());
    CHECK_FALSE(fs::exists(w.folder.file("a-slow.tif")));
    CHECK_FALSE(w.failedText.has_value());
    CHECK_FALSE(w.refused.has_value());
    CHECK(fs::is_empty(w.work.path()));
}

TEST_CASE("Closing the window during a merge stops it, then closes", "[app][window][tools]") {
    Window w;
    w.answer = MainWindow::ExternalToolChoice{FrameMode::Original, 0};
    const ExternalTool slow = withMerge(fakeTool("Slow", "-slow", {"sleep", "30"}));
    w.window.runExternalTool(slow, {w.path("a.dng"), w.path("b.dng")}, {}, w.work.path());
    REQUIRE(QTest::qWaitFor([&] { return w.status().message().contains("running"); }, 60000));
    w.window.close();
    CHECK(w.window.isVisible());
    CHECK(w.status().message().contains("stopping"));
    const ExternalTool second = withMerge(fakeTool("Second", "-second", {"sleep", "30"}));
    w.window.runExternalTool(second, {w.path("a.dng"), w.path("b.dng")}, {}, w.work.path());
    CHECK_FALSE(w.status().message().contains("Second"));
    CHECK(w.status().message().contains("closing"));
    REQUIRE(QTest::qWaitFor([&] { return !w.window.isVisible(); }, 60000));
    CHECK_FALSE(fs::exists(w.folder.file("a-slow.tif")));
    CHECK(fs::is_empty(w.work.path()));
}

TEST_CASE("Notices of a run are shown", "[app][window][tools]") {
    Window w;
    w.answer = MainWindow::ExternalToolChoice{FrameMode::ApplySettings, 0};
    ExternalTool pano = fakeTool("Pano", "-pano", {"merge", "{output}", "{first}"});
    pano.kind = ExternalToolKind::Panorama;
    w.window.runExternalTool(pano, {w.path("a.dng"), w.path("b.dng")}, {}, w.work.path());
    REQUIRE(QTest::qWaitFor([&] { return w.noticeText.has_value(); }, 60000));
    CHECK(w.noticeText->contains("no lens corrections"));
    CHECK(w.noticeText->contains("a.dng"));
    CHECK(w.noticeText->contains("b.dng"));
    CHECK(w.status().message().contains("1 notice"));
}
