#include "DebugLog.h"
#include "SettingsDeletion.h"
#include "support/TempDir.h"
#include "ui/DeleteSettingsDialog.h"
#include "ui/FilmStrip.h"
#include "ui/MainWindow.h"
#include "ui/PhotoView.h"
#include "ui/SettingSlider.h"
#include "ui/StatusLine.h"

#include <Photo.h>
#include <PhotoMarks.h>
#include <Sidecar.h>

#include <QApplication>
#include <QDoubleSpinBox>
#include <QFile>
#include <QPushButton>
#include <QRadioButton>
#include <QTest>
#include <QTimer>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

using namespace arraw;
using namespace arraw::app;

/// Delete Settings… from the film strip, in the window (ADR 059's amendment).

namespace {

namespace fs = std::filesystem;

/// A window over a folder of three shots, a open, each with an exposure of its own; b has marks
/// and a snapshot.
struct Window {
    test::TempDir folder;
    DebugLog debugLog;
    MainWindow window{debugLog};
    std::optional<SettingsDeletion> answer = SettingsDeletion::Active;
    std::size_t asked = 0;
    std::size_t askedCount = 0;
    QString askedName;
    QString askedDiscards;
    std::mutex mutex;
    std::vector<QString> trashed;     ///< File names of the copies the trash was given.
    std::vector<QByteArray> contents; ///< What the copies held.
    bool trashWorks = true;

    Window() {
        const fs::path fixtures(ARRAW_TEST_DATA_DIR);
        addShot(fixtures / "preview-32x24.dng", "a.dng", 0.5F, {});
        addShot(fixtures / "bayer-32x24.dng", "b.dng", 1.0F,
                PhotoMarks{.rating = 4, .label = ColorLabel::Green});
        addShot(fixtures / "bayer-32x24.dng", "c.dng", 2.0F, {});
        Snapshot draft;
        draft.name = "look";
        draft.created = std::chrono::sys_seconds{std::chrono::seconds{1'790'000'000}};
        addSnapshot(folder.file("b.dng"), readSidecar(folder.file("b.dng"))->snapshots.revision,
                    draft);
        window.setDeletePrompts(
            {[this](std::size_t count, const QString& name, const QString& discards) {
                ++asked;
                askedCount = count;
                askedName = name;
                askedDiscards = discards;
                return answer;
            }});
        setTrashFunction([this](const QString& path) {
            const std::scoped_lock lock(mutex);
            QFile file(path);
            if (file.open(QIODevice::ReadOnly)) {
                contents.push_back(file.readAll());
            }
            trashed.push_back(QFileInfo(path).fileName());
            return trashWorks && QFile::remove(path);
        });
        window.openInitialPath(folder.file("a.dng"));
        window.show();
        REQUIRE(QTest::qWaitForWindowExposed(&window));
        REQUIRE(QTest::qWaitFor([this] { return !view().wholeFrameImage().isNull(); }, 20000));
    }
    ~Window() {
        QTest::qWait(50);
        setTrashFunction({}); // The writer carries out what is queued when the window goes.
    }
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    void addShot(const fs::path& from, const char* name, float exposure,
                 const PhotoMarks& marks) const {
        const fs::path path = folder.file(name);
        fs::copy_file(from, path);
        const Photo bare = openPhoto(path);
        DevelopState state = bare.state();
        state.settings.tone.exposure = exposure;
        writeSidecar(Photo(path, bare.metadata(), state).with(marks));
    }

    [[nodiscard]] PhotoView& view() const {
        return *window.findChild<PhotoView*>();
    }
    [[nodiscard]] FilmStrip& strip() const {
        return *window.findChild<FilmStrip*>();
    }
    [[nodiscard]] StatusLine& status() const {
        return *window.findChild<StatusLine*>();
    }
    [[nodiscard]] QString path(const char* name) const {
        return QString::fromStdU16String(folder.file(name).u16string());
    }
    [[nodiscard]] double panelExposure() const {
        for (auto* row : window.findChildren<SettingSlider*>()) {
            if (row->key() == "exposure") {
                return row->findChild<QDoubleSpinBox*>()->value();
            }
        }
        FAIL("no exposure row");
        throw;
    }
    void dragExposure(double value) const {
        for (auto* row : window.findChildren<SettingSlider*>()) {
            if (row->key() == "exposure") {
                emit row->editStarted();
                emit row->valueEdited(value);
                emit row->editFinished();
                return;
            }
        }
        FAIL("no exposure row");
    }
    [[nodiscard]] bool summaryShown() const {
        return QTest::qWaitFor(
            [this] { return status().message().contains("Deleted settings of"); }, 20000);
    }
    [[nodiscard]] std::string bytesOf(const char* name) const {
        std::ifstream stream(sidecarPath(folder.file(name)), std::ios::binary);
        return {std::istreambuf_iterator<char>(stream), {}};
    }
};

} // namespace

TEST_CASE("Deleting the active settings of a shot that is not open", "[app][window][delete]") {
    Window w;
    emit w.strip().deleteSettingsRequested({w.path("b.dng")});
    REQUIRE(w.summaryShown());
    CHECK(w.asked == 1);
    CHECK(w.askedCount == 1);
    CHECK(w.askedName == "b.dng");
    CHECK(w.askedDiscards.isEmpty());
    // The old sidecar went to the trash under its own name, with the settings in it.
    REQUIRE(w.trashed.size() == 1);
    CHECK(w.trashed.front() == "b.xmp");
    CHECK(w.contents.front().contains("exposure"));

    const auto after = readSidecar(w.folder.file("b.dng"));
    REQUIRE(after);
    CHECK_FALSE(after->state);
    CHECK(after->marks.rating == 4);
    CHECK(after->marks.label == ColorLabel::Green);
    CHECK(after->snapshots.entries.size() == 1);
}

TEST_CASE("Deleting everything takes the snapshots too", "[app][window][delete]") {
    Window w;
    w.answer = SettingsDeletion::Everything;
    emit w.strip().deleteSettingsRequested({w.path("b.dng"), w.path("c.dng")});
    REQUIRE(w.summaryShown());
    CHECK(w.askedCount == 2);
    CHECK(w.trashed.size() == 2);
    CHECK(readSidecar(w.folder.file("b.dng"))->snapshots.entries.empty());
    // c held nothing but settings: the sidecar is gone.
    CHECK_FALSE(fs::exists(sidecarPath(w.folder.file("c.dng"))));
    CHECK(readSidecar(w.folder.file("b.dng"))->marks.rating == 4);
}

TEST_CASE("Cancelling the question changes nothing", "[app][window][delete]") {
    Window w;
    w.answer = std::nullopt;
    const std::string bytes = w.bytesOf("b.dng");
    w.status().clearMessage();
    emit w.strip().deleteSettingsRequested({w.path("b.dng")});
    QTest::qWait(300);
    CHECK(w.asked == 1);
    CHECK(w.trashed.empty());
    CHECK(w.bytesOf("b.dng") == bytes);
    CHECK_FALSE(w.status().message().contains("Deleted settings of"));
}

TEST_CASE("A shot whose backup fails is left as it was and counted", "[app][window][delete]") {
    Window w;
    w.trashWorks = false;
    const std::string bytes = w.bytesOf("b.dng");
    emit w.strip().deleteSettingsRequested({w.path("b.dng")});
    REQUIRE(w.summaryShown());
    CHECK(w.status().message().contains("could not be changed"));
    CHECK(w.bytesOf("b.dng") == bytes);
}

TEST_CASE("A shot with no settings is not backed up", "[app][window][delete]") {
    Window w;
    writeSidecarMarks(w.folder.file("c.dng"), PhotoMarks{.rating = 1});
    fs::remove(sidecarPath(w.folder.file("c.dng")));
    writeSidecarMarks(w.folder.file("c.dng"), PhotoMarks{.rating = 1});
    const std::string bytes = w.bytesOf("c.dng");
    emit w.strip().deleteSettingsRequested({w.path("c.dng")});
    REQUIRE(w.summaryShown());
    CHECK(w.status().message().contains("no settings to delete"));
    CHECK(w.trashed.empty());
    CHECK(w.bytesOf("c.dng") == bytes);
}

TEST_CASE("The open photograph goes back to defaults and drops its unsaved edits",
          "[app][window][delete]") {
    Window w;
    w.dragExposure(1.5); // unsaved
    REQUIRE(w.panelExposure() == 1.5);
    emit w.strip().deleteSettingsRequested({w.path("a.dng")});
    REQUIRE(w.summaryShown());
    CHECK(w.askedName == "a.dng");
    CHECK(w.askedDiscards == "a.dng");
    CHECK(w.panelExposure() == 0.0);
    CHECK_FALSE(fs::exists(sidecarPath(w.folder.file("a.dng"))));
    // Nothing stale is left to save over the deletion.
    CHECK_FALSE(w.window.isWindowModified());
    QTest::qWait(200);
    CHECK_FALSE(fs::exists(sidecarPath(w.folder.file("a.dng"))));
}

TEST_CASE("A selection holding the open photograph deletes it and the others",
          "[app][window][delete]") {
    Window w;
    emit w.strip().deleteSettingsRequested({w.path("a.dng"), w.path("c.dng")});
    REQUIRE(
        QTest::qWaitFor([&] { return !fs::exists(sidecarPath(w.folder.file("c.dng"))); }, 20000));
    REQUIRE(w.summaryShown());
    CHECK(w.status().message().contains("Deleted settings of 2 shot"));
    CHECK(w.panelExposure() == 0.0);
    CHECK_FALSE(fs::exists(sidecarPath(w.folder.file("a.dng"))));
    CHECK(w.trashed.size() == 2);
}

TEST_CASE("The real question defaults to the active settings and to Cancel",
          "[app][window][delete]") {
    Window w;
    w.window.setDeletePrompts({}); // The real dialog.
    const std::string bytes = w.bytesOf("b.dng");
    bool activeChecked = false;
    bool everythingChecked = true;
    QString defaultText;
    QTimer::singleShot(0, [&] {
        auto* dialog = qobject_cast<DeleteSettingsDialog*>(QApplication::activeModalWidget());
        REQUIRE(dialog != nullptr);
        activeChecked = dialog->findChild<QRadioButton*>("deleteSettingsActiveOption")->isChecked();
        everythingChecked =
            dialog->findChild<QRadioButton*>("deleteSettingsEverythingOption")->isChecked();
        for (auto* button : dialog->findChildren<QPushButton*>()) {
            if (button->isDefault()) {
                defaultText = button->text();
            }
        }
        QTest::keyClick(dialog, Qt::Key_Return); // What Enter does.
    });
    emit w.strip().deleteSettingsRequested({w.path("b.dng")});
    CHECK(activeChecked);
    CHECK_FALSE(everythingChecked);
    CHECK(defaultText.contains("Cancel"));
    QTest::qWait(300);
    CHECK(w.bytesOf("b.dng") == bytes);

    // Choosing Everything and Delete.
    QTimer::singleShot(0, [&] {
        auto* dialog = qobject_cast<DeleteSettingsDialog*>(QApplication::activeModalWidget());
        REQUIRE(dialog != nullptr);
        dialog->findChild<QRadioButton*>("deleteSettingsEverythingOption")->setChecked(true);
        dialog->findChild<QPushButton*>("deleteSettingsDeleteButton")->click();
    });
    emit w.strip().deleteSettingsRequested({w.path("b.dng")});
    REQUIRE(w.summaryShown());
    CHECK(readSidecar(w.folder.file("b.dng"))->snapshots.entries.empty());
}
